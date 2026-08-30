#include <Arduino.h>
#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <PZEM004Tv30.h>

// ====================================================================
// ⚙️ การตั้งค่าระบบเชื่อมต่อ (Wi-Fi & Server Configurations) 10.129.130.20910.129.130.209
// ====================================================================

// 1. ตั้งค่า Wi-Fi ที่ตู้ชาร์จจะเชื่อมต่อ
#define WIFI_SSID     "S23FEGreadmeta"
#define WIFI_PASSWORD "0879834321"

// 2. ตั้งค่าไอดีประจำตู้ชาร์จนี้ (สำหรับลูกบ้านตู้ที่ 1 ให้ใช้รหัสนี้)
#define DEVICE_ID     "PEA-EVSE-001"

// 3. เลือกลิงก์เชื่อมโยง Server หลังบ้าน
// [ตัวเลือก A]: เชื่อมต่อผ่าน Cloudflare Tunnel สาธารณะจากนอกบ้าน (เทสจริงบ้านลูกบ้าน)
#define WS_HOST       "pea-evadaptor.devonix.dev"
#define WS_PORT       80
#define WS_URL        "/ws?role=charger&device_id=" DEVICE_ID
#define USE_SSL       false

// [ตัวเลือก B]: เชื่อมต่อในวง Wi-Fi เดียวกันที่ห้องแล็บ (พิมพ์เปิดคอมฯ คุณแล้วใส่ IP ตรงนี้)
// #define WS_HOST     "192.168.43.150" 
// #define WS_PORT     8080
// #define WS_URL      "/ws?role=charger&device_id=" DEVICE_ID
// #define USE_SSL     false

// ====================================================================
// 🔌 การกำหนดพินฮาร์ดแวร์ (Hardware Pin Definitions)
// ====================================================================
#define CP_PWM_PIN        4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)
#define CP_ADC_PIN        39   // พินอ่านค่าแรงดัน CP (Input-Only)
#define CP_INPUT_ADC_PIN  34   // พินอ่านค่าแรงดัน CP ฝั่งตู้ชาร์จหลัก (Input CP)

// พินสำหรับหลอกตู้ชาร์จหลักว่ารถเชื่อมต่อ (สวิตช์ MOSFET/NPN)
#define VEHICLE_SIM_B_PIN  22   // คุมตัวต้านทาน 2.7kΩ (สเตท B)
#define VEHICLE_SIM_C_PIN  19   // คุมตัวต้านทาน 1.3kΩ (สเตท C)

// พินสำหรับขับสัญญาณไฟ Pilot Light 12V (ผ่านทรานซิสเตอร์ 2N3904)
#define STATUS_LED_PIN     25   // ขาคุมสวิตช์ไฟโชว์สถานะตู้ชาร์จ

// พินสำหรับ PZEM-004T v3.0 (HardwareSerial 2)
#define PZEM_RX_PIN   14
#define PZEM_TX_PIN   13

// ====================================================================
// 📦 ตัวแปรและวัตถุควบคุมหลัก (Global Variables & Objects)
// ====================================================================
PZEM004Tv30 pzem(Serial2, PZEM_RX_PIN, PZEM_TX_PIN);
WebSocketsClient webSocket;

enum EVState {
    STATE_A,                    // Standby (No EV, +12V DC)
    STATE_B_NORMAL,             // Connected Normal (+9V)
    STATE_B_DIODE_FAULT,        // Connected with Diode Fault (+9V)
    STATE_C_NORMAL,             // Charging Normal (+6V)
    STATE_C_DIODE_FAULT,        // Charging with Diode Fault (+6V)
    STATE_E_SHORT,              // CP Short to Ground (0V)
    STATE_UNKNOWN
};

EVState currentState = STATE_A;
uint32_t lastPrintTime = 0;
uint32_t lastTelemetryTime = 0;

// ค่า Duty Cycle และระดับกระแสจำลองเริ่มต้น (16A ➔ 26.6% Duty)
uint32_t currentDutyVal = 273;  // 273/1023 (ประมาณ 26.6% Duty Cycle)
float currentAmps = 16.0;

// ตัวแปรเก็บค่าแรงดันเฉลี่ย
float minVoltGlobal = 0.0;
float maxVoltGlobal = 0.0;
float inputMinVoltGlobal = 0.0;
float inputMaxVoltGlobal = 0.0;

// การอนุญาตให้ชาร์จไฟจากระบบหลังบ้าน
bool isChargingAllowed = true;
bool hasChargeStarted = false;
bool isPZEMActive = false;

// ข้อมูลไฟฟ้าอ่านจาก PZEM-004T
float pzemVoltage = 0.0;
float pzemCurrent = 0.0;
float pzemPower = 0.0;
float pzemEnergy = 0.0;
uint32_t lastPZEMReadTime = 0;

// ====================================================================
// 🛠️ ฟังก์ชันย่อยสำหรับ PWM และการระบุสถานะ
// ====================================================================
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  void initPWM(uint8_t pin) {
      ledcAttach(pin, 1000, 10); // 1 kHz, 10-bit (0-1023)
  }
  void setPWMDuty(uint8_t pin, uint32_t dutyVal) {
      ledcWrite(pin, dutyVal);
  }
#else
  const uint8_t ledc_channel = 0;
  void initPWM(uint8_t pin) {
      ledcSetup(ledc_channel, 1000, 10);
      ledcAttachPin(pin, ledc_channel);
  }
  void setPWMDuty(uint8_t pin, uint32_t dutyVal) {
      ledcWrite(ledc_channel, dutyVal);
  }
#endif

// แปลงสเตทเป็นชื่อส่งให้ฐานข้อมูลคลาวด์
const char* stateToDBString(EVState state) {
    switch (state) {
        case STATE_A: return "STATE_A";
        case STATE_B_NORMAL: return "STATE_B";
        case STATE_B_DIODE_FAULT: return "STATE_B"; // ยุบรวมตามการแสดงผล
        case STATE_C_NORMAL: return "STATE_C";
        case STATE_C_DIODE_FAULT: return "STATE_C";
        case STATE_E_SHORT: return "STATE_E";
        default: return "STATE_A";
    }
}

const char* stateToString(EVState state) {
    switch (state) {
        case STATE_A: return "STATE A (Standby)";
        case STATE_B_NORMAL: return "STATE B (Connected)";
        case STATE_B_DIODE_FAULT: return "STATE B (Diode Fault) ⚠️";
        case STATE_C_NORMAL: return "STATE C (Charging...) ⚡";
        case STATE_C_DIODE_FAULT: return "STATE C (Diode Fault) ⚠️";
        case STATE_E_SHORT: return "STATE E (Short to GND) ❌";
        default: return "UNKNOWN";
    }
}

// ====================================================================
// 📡 ฟังก์ชันควบคุมการทำงานของ WebSocket Client
// ====================================================================

// ส่งข้อมูลตรวจวัดค่าไฟฟ้า (Telemetry) ไปหาคอมพิวเตอร์ Server
void sendTelemetry() {
    if (!webSocket.isConnected()) return;

    StaticJsonDocument<384> doc;
    doc["type"] = "telemetry";
    doc["device_id"] = DEVICE_ID;
    doc["state"] = stateToDBString(currentState);
    doc["voltage"] = pzemVoltage;
    doc["current"] = pzemCurrent;
    doc["power"] = pzemPower;
    doc["energy_kwh"] = pzemEnergy;
    doc["cp_min"] = minVoltGlobal;
    doc["cp_max"] = maxVoltGlobal;
    doc["cp_in_min"] = inputMinVoltGlobal;
    doc["cp_in_max"] = inputMaxVoltGlobal;
    float actualDutyPercent = 100.0f;
    if (currentState == STATE_A) {
        actualDutyPercent = 100.0f;
    } else if (currentState == STATE_B_NORMAL || currentState == STATE_C_NORMAL) {
        actualDutyPercent = (isChargingAllowed && (inputMinVoltGlobal < 0.5f && inputMaxVoltGlobal > 2.0f)) ? ((currentDutyVal / 1023.0f) * 100.0f) : 100.0f;
    } else {
        actualDutyPercent = (currentDutyVal / 1023.0f) * 100.0f;
    }
    doc["duty"] = actualDutyPercent;
    doc["limit"] = currentAmps;
    doc["allowed"] = isChargingAllowed;
    doc["started"] = hasChargeStarted;

    String jsonString;
    serializeJson(doc, jsonString);
    webSocket.sendTXT(jsonString);
    Serial.println("Pushed Telemetry data to cloud: " + jsonString);
}

// รับคำสั่งและตอบสนองการควบคุมจากหน้า Dashboard
void webSocketEvent(WStype_t type, uint8_t * payload, size_t length) {
    switch(type) {
        case WStype_DISCONNECTED:
            Serial.println("[WS] Disconnected from server.");
            break;
        case WStype_CONNECTED:
            Serial.println("[WS] Connected to Server successfully!");
            // ส่งค่าบอกการออนไลน์ทันทีครั้งแรก
            sendTelemetry();
            break;
        case WStype_TEXT: {
            Serial.printf("[WS] Received payload: %s\n", payload);
            
            StaticJsonDocument<200> doc;
            DeserializationError error = deserializeJson(doc, payload);
            if (error) {
                Serial.println("Failed to parse JSON command from server.");
                return;
            }

            const char* type = doc["type"];
            if (type && String(type) == "control") {
                const char* command = doc["command"];
                
                // 1. คำสั่งสั่งสับเปลี่ยนสถานะสากล (เริ่มชาร์จ / หยุดชาร์จ)
                if (command && String(command) == "set_state") {
                    const char* value = doc["value"];
                    if (String(value) == "STATE_C") {
                        isChargingAllowed = true;
                        Serial.println(">>> [REMOTE COMMAND] Start Charging Approved (State C) <<<");
                    } else if (String(value) == "STATE_B") {
                        isChargingAllowed = false;
                        Serial.println(">>> [REMOTE COMMAND] Stop Charging Enforced (State B) <<<");
                    }
                }
                
                // 2. คำสั่งควบคุมตั้งค่าจำกัดกระแสไฟฟ้า (PWM Duty Cycle Change)
                if (command && String(command) == "limit_current") {
                    float ampLimit = doc["value"];
                    if (ampLimit >= 6.0f && ampLimit <= 32.0f) {
                        currentAmps = ampLimit;
                        // คำนวณหาค่า Duty Cycle: Amps / 0.6 = Duty %
                        float dutyPercent = currentAmps / 0.6f;
                        currentDutyVal = (uint32_t)((dutyPercent / 100.0f) * 1023.0f);
                        Serial.printf(">>> [REMOTE COMMAND] Current Limit updated to %.1fA (Duty: %d) <<<\n", currentAmps, currentDutyVal);
                    }
                }
            }
            break;
        }
        default:
            break;
    }
}

// ฟังก์ชันควบคุมไฟสถานะ Pilot Light 12V (กะพริบไม่หน่วงเวลา/Non-blocking)
void updateStatusLED() {
    static uint32_t lastLEDToggle = 0;
    static bool ledState = false;
    uint32_t interval = 0; // 0 = กำหนดสถานะนิ่ง

    switch (currentState) {
        case STATE_A:
            // Standby -> ไฟดับลง
            digitalWrite(STATUS_LED_PIN, LOW);
            return;
        case STATE_B_NORMAL:
            // Connected -> ไฟสว่างค้าง
            digitalWrite(STATUS_LED_PIN, HIGH);
            return;
        case STATE_C_NORMAL:
            // Charging -> กะพริบช้าต่อเนื่อง (เปิด 500ms, ดับ 500ms)
            interval = 500;
            break;
        case STATE_B_DIODE_FAULT:
        case STATE_C_DIODE_FAULT:
        case STATE_E_SHORT:
            // Error -> กะพริบถี่ๆ รวดเร็ว (เปิด 100ms, ดับ 100ms)
            interval = 100;
            break;
        default:
            digitalWrite(STATUS_LED_PIN, LOW);
            return;
    }

    if (interval > 0) {
        if (millis() - lastLEDToggle >= interval) {
            lastLEDToggle = millis();
            ledState = !ledState;
            digitalWrite(STATUS_LED_PIN, ledState ? HIGH : LOW);
        }
    }
}

// ====================================================================
// ⚙️ SETUP & LOOP
// ====================================================================

void setup() {
    Serial.begin(115200);
    delay(1000);
    
    // บังคับเริ่มทำงานพอร์ต Hardware Serial สำหรับ PZEM เพื่อป้องกัน Static Init Fail
    Serial2.begin(9600, SERIAL_8N1, PZEM_RX_PIN, PZEM_TX_PIN);

    Serial.println("\n=======================================================");
    Serial.println("🔌 PEA EVSE Smart Adaptor Simulator - WebSocket Node");
    Serial.println("=======================================================");

    pinMode(VEHICLE_SIM_B_PIN, OUTPUT);
    pinMode(VEHICLE_SIM_C_PIN, OUTPUT);
    pinMode(STATUS_LED_PIN, OUTPUT);
    
    // ตั้งต้นที่สแตนด์บายดั้งเดิม (State A)
    digitalWrite(VEHICLE_SIM_B_PIN, LOW);
    digitalWrite(STATUS_LED_PIN, LOW); // เริ่มแรกให้ไฟเขียวดับ
    digitalWrite(VEHICLE_SIM_C_PIN, LOW);

    analogReadResolution(12);
    pinMode(CP_INPUT_ADC_PIN, INPUT);

    initPWM(CP_PWM_PIN);
    setPWMDuty(CP_PWM_PIN, 1023); // Constant +12V DC (State A)
    currentState = STATE_A;

    // เชื่อมต่อ Wi-Fi
    Serial.printf("\n📡 Connecting to Wi-Fi SSID: %s...\n", WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    
    int wifiTimeout = 0;
    while (WiFi.status() != WL_CONNECTED && wifiTimeout < 20) {
        delay(500);
        Serial.print(".");
        wifiTimeout++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\n✅ Wi-Fi Connected!");
        Serial.print("Local IP Address: ");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println("\n❌ Wi-Fi Failed. Running in offline fallback.");
    }

    // เริ่มต้นระบบติดต่อหลังบ้านผ่าน WebSocket Client
    webSocket.begin(WS_HOST, WS_PORT, WS_URL);
    webSocket.onEvent(webSocketEvent);
    webSocket.setReconnectInterval(5000); // หากการเชื่อมต่อหลุด ให้ลองต่อใหม่ทุกๆ 5 วินาที
    Serial.println("📡 WebSocket service started.");
}

void loop() {
    // 1. จัดการการเชื่อมต่อ WebSocket เบื้องหลัง
    webSocket.loop();

    // 2. อ่านค่าไฟฟ้าจาก PZEM-004T ทุก 1.5 วินาที
    if (millis() - lastPZEMReadTime >= 1500) {
        lastPZEMReadTime = millis();
        float v = pzem.voltage();
        float i = pzem.current();
        float p = pzem.power();
        float e = pzem.energy();

        if (!isnan(v)) {
            pzemVoltage = v;
            if (v > 50.0f) isPZEMActive = true;
        } else {
            pzemVoltage = 0;
        }

        if (!isnan(i)) {
            pzemCurrent = i;
        } else {
            pzemCurrent = 0;
        }

        if (!isnan(p)) {
            pzemPower = p;
        } else {
            pzemPower = 0;
        }

        if (!isnan(e)) pzemEnergy = e;
        // หมายเหตุ: ไม่รีเซ็ต pzemEnergy เพราะเป็นค่าสะสม (kWh)

        // ระบบป้องกันตัดความปลอดภัย (AC Drop Check):
        if (isPZEMActive && hasChargeStarted && pzemVoltage < 50.0f) {
            isChargingAllowed = false;
            hasChargeStarted = false;
            setPWMDuty(CP_PWM_PIN, 1023);
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
            Serial.println("\n>>> [AUTO UNLOCK] AC Power lost. Reset simulated State B. <<<\n");
            sendTelemetry();
        }
    }

    // 3. อ่านและประมวลผลแรงดันจาก CP ADC (ตัวกรองความถี่เร็ว 200 ครั้ง)
    int maxVal = 0, minVal = 4095;
    for (int i = 0; i < 200; i++) {
        int val = analogRead(CP_ADC_PIN);
        if (val > maxVal) maxVal = val;
        if (val < minVal) minVal = val;
    }
    float minVolt = (minVal * 3.3) / 4095.0;
    float maxVolt = (maxVal * 3.3) / 4095.0;
    minVoltGlobal = minVolt;
    maxVoltGlobal = maxVolt;

    // อ่านฝั่ง Input CP (ตู้ชาร์จหลัก)
    int inputMaxVal = 0, inputMinVal = 4095;
    for (int i = 0; i < 200; i++) {
        int val = analogRead(CP_INPUT_ADC_PIN);
        if (val > inputMaxVal) inputMaxVal = val;
        if (val < inputMinVal) inputMinVal = val;
    }
    inputMinVoltGlobal = (inputMinVal * 3.3) / 4095.0;
    inputMaxVoltGlobal = (inputMaxVal * 3.3) / 4095.0;

    // 4. วิเคราะห์หาสเตทจำลอง
    EVState currentCandidate = STATE_UNKNOWN;
    bool primaryEVSEHasPWM = (inputMinVoltGlobal < 0.5f && inputMaxVoltGlobal > 2.0f);
    bool isPWMActive = (currentState != STATE_A) && isChargingAllowed && primaryEVSEHasPWM;

    if (maxVolt > 3.1) {
        currentCandidate = STATE_A;
    } else if (maxVolt > 2.65) {
        currentCandidate = (isPWMActive && minVolt > 0.08) ? STATE_B_DIODE_FAULT : STATE_B_NORMAL;
    } else if (maxVolt > 2.10) {
        currentCandidate = (isPWMActive && minVolt > 0.08) ? STATE_C_DIODE_FAULT : STATE_C_NORMAL;
    } else {
        currentCandidate = STATE_E_SHORT;
    }

    if (currentState == STATE_C_NORMAL && isPZEMActive && pzemVoltage > 180.0f) {
        hasChargeStarted = true;
    }

    // 5. Debounce Filter (ตัวกรองความสม่ำเสมอของสเตท)
    static EVState debouncedState = STATE_A;
    static EVState lastCandidateState = STATE_A;
    static uint32_t candidateCount = 0;

    if (currentCandidate == lastCandidateState) {
        candidateCount++;
        if (candidateCount >= 8) {
            if (debouncedState != currentCandidate) {
                debouncedState = currentCandidate;
                currentState = currentCandidate;
                Serial.printf("\n[STATE CHANGE] %s\n", stateToString(currentState));
                
                // ทำการตั้งค่าสถานะสิทธิ์เริ่มต้นในแต่ละสเตท (Side-effects เท่านั้น)
                switch (currentState) {
                    case STATE_A:
                        isChargingAllowed = true;
                        hasChargeStarted = false;
                        break;
                    case STATE_B_DIODE_FAULT:
                    case STATE_C_DIODE_FAULT:
                    case STATE_E_SHORT:
                        isChargingAllowed = false;
                        break;
                    default:
                        break;
                }
                // ส่งรายงานสเตทใหม่ทันทีผ่าน WebSocket
                sendTelemetry();
            }
        }
    } else {
        lastCandidateState = currentCandidate;
        candidateCount = 1;
    }

    // 5.5 ซิงค์พินจำลองสถานะและสัญญาณพัลส์ PWM ส่งออก (อัปเดตตอบสนองเรียลไทม์)
    uint32_t targetDuty = 1023;
    if (currentState == STATE_A) {
        targetDuty = 1023;
        digitalWrite(VEHICLE_SIM_B_PIN, LOW);
        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
    } else if (currentState == STATE_B_NORMAL) {
        digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
        targetDuty = isPWMActive ? currentDutyVal : 1023;
    } else if (currentState == STATE_C_NORMAL) {
        if (isChargingAllowed) {
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, HIGH);
            targetDuty = isPWMActive ? currentDutyVal : 1023;
        } else {
            // หากโดนสั่งบล็อค/หยุดชาร์จ: ปลดขั้วจำลองตัวต้านทาน 1.3kΩ และหยุดปล่อยคลื่นพัลส์ (กลายเป็น State B/A)
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
            targetDuty = 1023;
        }
    } else { // Fault states
        digitalWrite(VEHICLE_SIM_B_PIN, LOW);
        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
        targetDuty = currentDutyVal;
    }

    // ตรวจเช็คเพื่อเปลี่ยนเกตสัญญาณพัลส์จริงของขา CP
    static uint32_t lastTargetDuty = 9999;
    if (targetDuty != lastTargetDuty) {
        setPWMDuty(CP_PWM_PIN, targetDuty);
        lastTargetDuty = targetDuty;
    }

    // พิมพ์รายงานลง Serial มอนิเตอร์ในลูปหลักเฉพาะเวลาที่สถานะจำลองพินเปลี่ยนไป
    static int lastSimB = -1;
    static int lastSimC = -1;
    int currentSimB = digitalRead(VEHICLE_SIM_B_PIN);
    int currentSimC = digitalRead(VEHICLE_SIM_C_PIN);
    if (currentSimB != lastSimB || currentSimC != lastSimC) {
        lastSimB = currentSimB;
        lastSimC = currentSimC;
        Serial.printf("[ACTUATOR SYNC] Outputs applied: Sim_B=%s, Sim_C=%s, Actual PWM Duty=%d\n",
                      currentSimB ? "HIGH" : "LOW",
                      currentSimC ? "HIGH" : "LOW",
                      targetDuty);
    }

    // 6. ส่งรายงานข้อมูลเรียลไทม์หา Server ทุก 3 วินาที
    if (millis() - lastTelemetryTime >= 3000) {
        lastTelemetryTime = millis();
        sendTelemetry();
    }

    // 7. พิมพ์ดูข้อมูลผ่าน Serial Monitor ทุกๆ 500ms
    if (millis() - lastPrintTime >= 500) {
        lastPrintTime = millis();
        const char* simEVState = "A (Disconnected)";
        if (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) {
            simEVState = digitalRead(VEHICLE_SIM_C_PIN) ? "C (Charging)" : "B (Connected)";
        }
        Serial.printf("[MONITOR] Volt: %0.2fV-%0.2fV | State: %s | Sim EV: %s | PZEM: %.1fV, %.2fA, %.1fW, %.3fkWh | WS: %s\n",
                      minVolt, maxVolt, stateToString(currentState), simEVState,
                      pzemVoltage, pzemCurrent, pzemPower, pzemEnergy,
                      webSocket.isConnected() ? "ONLINE" : "OFFLINE");
    }

    // อัปเดตการทำงานของไฟ Pilot Light คุมสถานะ
    updateStatusLED();

    delay(15);
}

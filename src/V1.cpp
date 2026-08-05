#include <Arduino.h>

#define CP_PWM_PIN    4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)
#define CP_ADC_PIN    35   // พินอ่านค่าแรงดัน CP (Input-Only)
#define RELAY_PIN     2    // พินสั่งงานรีเลย์คอนแทกเตอร์ (ไฟ LED บนบอร์ดจะติดเมื่อ Relay ทำงาน)

// กำหนดพินสำหรับหลอดไฟแสดงสถานะ 5 สี
#define LED_GREEN_PIN    26   // สีเขียว: State A (Standby / พร้อมใช้งาน)
#define LED_YELLOW_PIN   25   // สีเหลือง: State B (Connected / ต่อรถแล้ว)
#define LED_BLUE_PIN     17   // สีน้ำเงิน: State C (Charging / กำลังชาร์จ)
#define LED_ORANGE_PIN   16   // สีส้ม: Diode Fault (Warning / น้ำเข้าปลั๊ก)
#define LED_RED_PIN      27   // สีแดง: State E (Critical Fault / สายช็อตลงกราวด์)

// กำหนดพินสำหรับโมดูลสวิตช์ 4 ปุ่ม (ST004)
#define BUTTON_6A_PIN    18   // ปุ่ม 1 (แดง): ตั้งพิกัด 6A (10% Duty)
#define BUTTON_16A_PIN   19   // ปุ่ม 2 (เหลือง): ตั้งพิกัด 16A (26.6% Duty)
#define BUTTON_32A_PIN   23   // ปุ่ม 3 (เขียว): ตั้งพิกัด 32A (53.3% Duty)
#define BUTTON_40A_PIN   5    // ปุ่ม 4 (น้ำเงิน): ตั้งพิกัด 40A (66.6% Duty)

// ตรวจสอบเวอร์ชัน Arduino ESP32 เพื่อใช้ฟังก์ชันให้ถูกต้อง
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  void initPWM(uint8_t pin) {
      ledcAttach(pin, 1000, 10); // ความถี่ 1 kHz, ความละเอียด 10 บิต (0-1023)
  }
  void setPWMDuty(uint8_t pin, uint32_t dutyVal) {
      ledcWrite(pin, dutyVal);
  }
#else
  const uint8_t ledc_channel = 0;
  void initPWM(uint8_t pin) {
      ledcSetup(ledc_channel, 1000, 10); // ช่อง 0, 1 kHz, 10 บิต
      ledcAttachPin(pin, ledc_channel);
  }
  void setPWMDuty(uint8_t pin, uint32_t dutyVal) {
      ledcWrite(ledc_channel, dutyVal);
  }
#endif

// การแบ่งประเภทของสถานะการชาร์จตามมาตรฐาน IEC 61851-1 และผลวัดจริง
enum EVState {
    STATE_A,                    // Standby (No EV, +12V DC)
    STATE_B_NORMAL,             // Connected Normal (+9V / -12V)
    STATE_B_DIODE_FAULT,        // Connected with Diode Fault (+9V / -9V)
    STATE_C_NORMAL,             // Charging Normal (+6V / -12V)
    STATE_C_DIODE_FAULT,        // Charging with Diode Fault (+6V / -6V)
    STATE_E_SHORT,              // CP Short to Ground (0V DC -> ~1.53V at MCU)
    STATE_UNKNOWN
};

EVState currentState = STATE_UNKNOWN;
uint32_t lastPrintTime = 0;

// ค่า Duty Cycle และระดับกระแสจำลองเริ่มต้น (ค่าเริ่มต้น: 16A กระแสมาตรฐาน)
uint32_t currentDutyVal = 273;  // 26.6% ของ 1023
float currentAmps = 16.0;

// แปลงสถานะเป็นข้อความภาษาไทย/อังกฤษสำหรับ Serial Monitor
const char* stateToString(EVState state) {
    switch (state) {
        case STATE_A: return "STATE A (Standby - Disconnected)";
        case STATE_B_NORMAL: return "STATE B (Connected - EV Detected)";
        case STATE_B_DIODE_FAULT: return "STATE B [DIODE FAULT / WATER INGRESS!] ⚠️";
        case STATE_C_NORMAL: return "STATE C (Charging... RELAY ON) ⚡";
        case STATE_C_DIODE_FAULT: return "STATE C [DIODE FAULT / WATER INGRESS!] ⚠️";
        case STATE_E_SHORT: return "STATE E [CP SHORT TO GND / ERROR!] ❌";
        default: return "UNKNOWN STATE";
    }
}

// ฟังก์ชันควบคุมการทำงานของหลอดไฟ LED ตามสถานะชาร์จ
void updateLEDs(EVState state) {
    // ปิดไฟ LED ทุกสีเป็นค่าเริ่มต้น
    digitalWrite(LED_GREEN_PIN, LOW);
    digitalWrite(LED_YELLOW_PIN, LOW);
    digitalWrite(LED_BLUE_PIN, LOW);
    digitalWrite(LED_ORANGE_PIN, LOW);
    digitalWrite(LED_RED_PIN, LOW);

    // เปิดเฉพาะไฟดวงที่ต้องการแสดงสถานะปัจจุบัน
    switch (state) {
        case STATE_A:
            digitalWrite(LED_GREEN_PIN, HIGH); // สีเขียว: รอรถเชื่อมต่อ
            break;
        case STATE_B_NORMAL:
            digitalWrite(LED_YELLOW_PIN, HIGH); // สีเหลือง: เชื่อมต่อแล้ว รอสั่งชาร์จ
            break;
        case STATE_C_NORMAL:
            digitalWrite(LED_BLUE_PIN, HIGH); // สีน้ำเงิน: กำลังชาร์จไฟ
            break;
        case STATE_B_DIODE_FAULT:
        case STATE_C_DIODE_FAULT:
            digitalWrite(LED_ORANGE_PIN, HIGH); // สีส้ม: เกิดไฟตกคร่อมไดโอดผิดปกติ (น้ำเข้า)
            break;
        case STATE_E_SHORT:
            digitalWrite(LED_RED_PIN, HIGH); // สีแดง: สายช็อตลงกราวด์อย่างรุนแรง
            break;
        default:
            break;
    }
}

// ฟังก์ชันสำหรับอ่านโมดูลสวิตช์ปุ่มกดและอัปเดตกระแส PWM
void readButtons() {
    static uint32_t lastDebounceTime = 0;
    if (millis() - lastDebounceTime < 250) return; // Debounce 250ms

    bool changed = false;

    // ตรวจสอบการกดปุ่ม (Active-Low)
    if (digitalRead(BUTTON_6A_PIN) == LOW) {
        currentDutyVal = 102; // 10%
        currentAmps = 6.0;
        changed = true;
        Serial.printf("\n>>> 🔴 ปุ่มที่ 1 (แดง): ปรับพิกัดกระแสชาร์จเป็น 6.0 A (PWM Duty: 10.0%%) <<<\n");
        lastDebounceTime = millis();
    }
    else if (digitalRead(BUTTON_16A_PIN) == LOW) {
        currentDutyVal = 273; // 26.6%
        currentAmps = 16.0;
        changed = true;
        Serial.printf("\n>>> 🟡 ปุ่มที่ 2 (เหลือง): ปรับพิกัดกระแสชาร์จเป็น 16.0 A (PWM Duty: 26.6%%) <<<\n");
        lastDebounceTime = millis();
    }
    else if (digitalRead(BUTTON_32A_PIN) == LOW) {
        currentDutyVal = 546; // 53.3%
        currentAmps = 32.0;
        changed = true;
        Serial.printf("\n>>> 🟢 ปุ่มที่ 3 (เขียว): ปรับพิกัดกระแสชาร์จเป็น 32.0 A (PWM Duty: 53.3%%) <<<\n");
        lastDebounceTime = millis();
    }
    else if (digitalRead(BUTTON_40A_PIN) == LOW) {
        currentDutyVal = 682; // 66.6%
        currentAmps = 40.0;
        changed = true;
        Serial.printf("\n>>> 🔵 ปุ่มที่ 4 (น้ำเงิน): ปรับพิกัดกระแสชาร์จเป็น 40.0 A (PWM Duty: 66.6%%) <<<\n");
        lastDebounceTime = millis();
    }

    if (changed) {
        if (currentState != STATE_A) {
            setPWMDuty(CP_PWM_PIN, currentDutyVal);
        }
    }
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=======================================================");
    Serial.println("🔌 เริ่มต้นระบบควบคุมและทดสอบสถานะ EVSE (A, B, C, E, Diode Fault)");
    Serial.println("=======================================================");

    // 1. ตั้งค่าพิน Relay
    pinMode(RELAY_PIN, OUTPUT);
    digitalWrite(RELAY_PIN, LOW); // ปิดไว้ก่อน

    // 2. ตั้งค่าพินหลอดไฟ LED ทั้ง 5 สีเป็น Output
    pinMode(LED_GREEN_PIN, OUTPUT);
    pinMode(LED_YELLOW_PIN, OUTPUT);
    pinMode(LED_BLUE_PIN, OUTPUT);
    pinMode(LED_ORANGE_PIN, OUTPUT);
    pinMode(LED_RED_PIN, OUTPUT);

    // ปิดหลอดไฟทั้งหมดในตอนเริ่มต้น
    updateLEDs(STATE_UNKNOWN);

    // 3. ตั้งค่าพินปุ่มกดเป็น Input แบบใช้ Pull-up
    pinMode(BUTTON_6A_PIN, INPUT_PULLUP);
    pinMode(BUTTON_16A_PIN, INPUT_PULLUP);
    pinMode(BUTTON_32A_PIN, INPUT_PULLUP);
    pinMode(BUTTON_40A_PIN, INPUT_PULLUP);

    // 4. ตั้งความละเอียด ADC เป็น 12 บิต (0-4095)
    analogReadResolution(12);

    // 5. เริ่มส่งสัญญาณ PWM 1 kHz
    initPWM(CP_PWM_PIN);
    
    // ตั้งต้นให้เป็น State A (DC constant +12V -> 100% duty)
    setPWMDuty(CP_PWM_PIN, 1023); 
    currentState = STATE_A;
    updateLEDs(STATE_A); // เปิดไฟสีเขียวแสดงว่าบอร์ดพร้อมทำงานแล้ว
    Serial.println(">>> บอร์ดเริ่มส่งสัญญาณ DC +12V (State A) รอเชื่อมต่อ <<<");
}

void loop() {
    // 1. อ่านปุ่มกดเพื่อเปลี่ยนค่ากระแส/Duty Cycle
    readButtons();

    // 2. อ่านค่าแรงดันแบบรวดเร็วพิเศษ 200 ครั้ง (ใช้เวลา ~2ms เพื่อเก็บยอดคลื่น 1 kHz ให้ครบถ้วน)
    int maxVal = 0;
    int minVal = 4095;
    for (int i = 0; i < 200; i++) {
        int val = analogRead(CP_ADC_PIN);
        if (val > maxVal) maxVal = val;
        if (val < minVal) minVal = val;
    }
    
    float minVolt = (minVal * 3.3) / 4095.0;
    float maxVolt = (maxVal * 3.3) / 4095.0;

    // 3. วิเคราะห์หาสถานะจากแรงดันจริงที่ป้อนกลับเข้า MCU (ตามค่าคาริเบรตจริง)
    EVState currentCandidate = STATE_UNKNOWN;
    
    // หากระบบอยู่ใน State A (จ่ายไฟกระแสตรง +12V ค้างไว้) 
    // สัญญาณที่อ่านได้จะเป็น DC เสมอ ซึ่งค่าต่ำสุด (minVolt) จะอยู่สูงตามไปด้วย
    // ดังนั้นเราจะทำการข้ามการตรวจสอบ Diode Fault ไปชั่วคราวจนกว่าจะเริ่มปล่อยสัญญาณ PWM จริง
    bool isPWMActive = (currentState != STATE_A);

    if (maxVolt > 3.1) {
        currentCandidate = STATE_A;
    } else if (maxVolt > 2.65) {
        // State B: Normal peak ~2.75V - 2.92V
        if (isPWMActive && minVolt > 0.08) {
            currentCandidate = STATE_B_DIODE_FAULT;
        } else {
            currentCandidate = STATE_B_NORMAL;
        }
    } else if (maxVolt > 2.10) {
        // State C: Normal peak ~2.28V - 2.41V
        if (isPWMActive && minVolt > 0.08) {
            currentCandidate = STATE_C_DIODE_FAULT;
        } else {
            currentCandidate = STATE_C_NORMAL;
        }
    } else {
        // State E: Peak < 1.9V (Flat near bias voltage ~1.53V)
        currentCandidate = STATE_E_SHORT;
    }

    // 4. Debounce filter: ตรวจสอบความนิ่งของสถานะ (ต้องนิ่งติดต่อกัน 8 รอบ หรือ ~120-150ms)
    static EVState debouncedState = STATE_A;
    static EVState lastCandidateState = STATE_A;
    static uint32_t candidateCount = 0;

    if (currentCandidate == lastCandidateState) {
        candidateCount++;
        if (candidateCount >= 8) {
            if (debouncedState != currentCandidate) {
                Serial.printf("\n[STATE CHANGE] %s ---> %s\n", stateToString(debouncedState), stateToString(currentCandidate));
                
                debouncedState = currentCandidate;
                currentState = currentCandidate;

                // อัปเดตอุปกรณ์ทางกายภาพ (Relay และ PWM) ตามสถานะใหม่
                switch (currentState) {
                    case STATE_A:
                        setPWMDuty(CP_PWM_PIN, 1023); // ดึงไฟตรง +12V DC
                        digitalWrite(RELAY_PIN, LOW); // ปลดรีเลย์
                        Serial.println("[ACTION] PWM Disabled (+12V DC). Contactor RELAY is OPEN.");
                        break;
                        
                    case STATE_B_NORMAL:
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // เริ่มปล่อยคลื่น PWM ตามพิกัดกระแสที่เลือก
                        digitalWrite(RELAY_PIN, LOW); // ปลดรีเลย์เพื่อรอรถตอบรับชาร์จ
                        Serial.printf("[ACTION] PWM Enabled (1kHz, %.1f%% Duty). Contactor RELAY is OPEN (Waiting for vehicle).\n", 
                                      (currentDutyVal * 100.0) / 1023.0);
                        break;
                        
                    case STATE_C_NORMAL:
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // สัญญาณ PWM คงเดิม
                        digitalWrite(RELAY_PIN, HIGH); // สับคอนแทกเตอร์ เริ่มการชาร์จไฟ! ⚡
                        Serial.printf("[ACTION] PWM Active (%.1f%% Duty). Contactor RELAY is CLOSED. Charging started! ⚡\n", 
                                      (currentDutyVal * 100.0) / 1023.0);
                        break;
                        
                    case STATE_B_DIODE_FAULT:
                    case STATE_C_DIODE_FAULT:
                        digitalWrite(RELAY_PIN, LOW); // ปลดคอนแทกเตอร์ทันทีเพื่อความปลอดภัย
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] DIODE FAULT DETECTED! Contactor RELAY is OPEN. PWM remains active for auto-recovery.");
                        break;
                        
                    case STATE_E_SHORT:
                        digitalWrite(RELAY_PIN, LOW); // ปลดคอนแทกเตอร์ทันทีเพื่อความปลอดภัย
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] SHORT TO GND DETECTED! Contactor RELAY is OPEN. PWM remains active for auto-recovery.");
                        break;
                        
                    default:
                        digitalWrite(RELAY_PIN, LOW);
                        break;
                }
                
                // อัปเดตไฟแสดงผล 5 สี
                updateLEDs(currentState);
            }
        }
    } else {
        lastCandidateState = currentCandidate;
        candidateCount = 1;
    }

    // 5. แสดงผลติดตามผ่าน Serial Monitor ทุกๆ 500ms
    if (millis() - lastPrintTime >= 500) {
        lastPrintTime = millis();
        Serial.printf("[MONITOR] Min: %4d (%0.2fV) | Max: %4d (%0.2fV) | Diff: %0.2fV | State: %s | Limit: %0.1f A (Duty: %0.1f%%) | Relay: %s\n",
                      minVal, minVolt, maxVal, maxVolt, (maxVolt - minVolt),
                      stateToString(currentState), currentAmps, (currentDutyVal * 100.0) / 1023.0,
                      digitalRead(RELAY_PIN) ? "ON (Charging)" : "OFF");
    }

    delay(15);
}

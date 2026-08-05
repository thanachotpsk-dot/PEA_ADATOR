#include <Arduino.h>

#define CP_PWM_PIN    4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)
#define CP_ADC_PIN    39   // พินอ่านค่าแรงดันฝั่งรถยนต์ (Output CP) -- ใช้พิน 39 ตามบอร์ดหลัก

// พินสำหรับหลอกบอร์ดชาร์จฝั่งรถยนต์ (สวิตช์ MOSFET)
#define VEHICLE_SIM_B_PIN  22   // คุม MOSFET 2.7kΩ (สเตท B)
#define VEHICLE_SIM_C_PIN  19   // คุม MOSFET 1.3kΩ (สเตท C)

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

String currentTestState = "A"; // สเตทที่เราสั่งคุมผ่าน Serial ('A', 'B', 'C', 'CC', 'CCC')

void setup() {
    Serial.begin(115200);
    delay(1000);
    
    // ตั้งความละเอียด ADC เป็น 12 บิต (0-4095)
    analogReadResolution(12);
    
    // ตั้งค่าพินอ่านระดับแรงดันกลับจากรถเป็นอินพุต
    pinMode(CP_ADC_PIN, INPUT);

    // ปลดจำลองสเตท MOSFET ทั้งหมดออกเพื่อป้องกันสัญญาณตีกลับระหว่างวัดค่าของรถจริง
    pinMode(VEHICLE_SIM_B_PIN, OUTPUT);
    pinMode(VEHICLE_SIM_C_PIN, OUTPUT);
    digitalWrite(VEHICLE_SIM_B_PIN, LOW);
    digitalWrite(VEHICLE_SIM_C_PIN, LOW);
    
    // เริ่มระบบ PWM
    initPWM(CP_PWM_PIN);
    setPWMDuty(CP_PWM_PIN, 1023); // สแตนด์บายเริ่มต้นที่สเตท A (+12V DC)

    Serial.println("\n=======================================================");
    Serial.println("🔍 เริ่มต้นระบบทดสอบและเก็บค่าแรงดันฝั่ง Output CP (GPIO 39)");
    Serial.println("⌨️ พิมพ์สถานะลงใน Serial Monitor เพื่อสั่งทดสอบทีละขั้นตอน:");
    Serial.println("   'A'   = สั่ง STATE A  (บอร์ดปล่อย DC +12V, ห้ามเสียบรถ)");
    Serial.println("   'B'   = สั่ง STATE B  (บอร์ดปล่อย DC +12V, เสียบรถได้เลย ปืนยังไม่ควรล็อค)");
    Serial.println("   'C'   = สั่ง STATE C  (บอร์ดปล่อย DC +12V, ยังไม่กดสั่งชาร์จ)");
    Serial.println("   'CC'  = สั่ง STATE CC (บอร์ดปล่อยคลื่น PWM 1 kHz, เริ่มกระบวนการชาร์จ/ปืนล็อค)");
    Serial.println("   'CCC' = สั่ง STATE CCC (บอร์ดปล่อย DC +12V, สั่งหยุดชาร์จ/ปืนคลายล็อค)");
    Serial.println("=======================================================");
}

void loop() {
    // ตรวจจับการพิมพ์สั่งสเตทผ่าน Serial Monitor
    if (Serial.available() > 0) {
        String input = Serial.readStringUntil('\n');
        input.trim();
        if (input.length() > 0) {
            // ปลุกสเตทตามคำสั่ง
            if (input.equalsIgnoreCase("A")) {
                currentTestState = "A";
                setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC
                Serial.println("\n>>> 🟢 [SWITCH STATE] ตั้งค่าการปล่อยไฟเป็น STATE A (DC +12V / สแตนด์บายเริ่มต้น) <<<");
            } 
            else if (input.equalsIgnoreCase("B")) {
                currentTestState = "B";
                setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC
                Serial.println("\n>>> 🟡 [SWITCH STATE] ตั้งค่าการปล่อยไฟเป็น STATE B (DC +12V / พร้อมเชื่อมต่อรถยนต์) <<<");
            } 
            else if (input.equalsIgnoreCase("C")) {
                currentTestState = "C";
                setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC
                Serial.println("\n>>> 🔵 [SWITCH STATE] ตั้งค่าการปล่อยไฟเป็น STATE C (DC +12V / รถพร้อมชาร์จแต่ยังไม่จ่ายพัลส์) <<<");
            } 
            else if (input.equalsIgnoreCase("CC")) {
                currentTestState = "CC";
                setPWMDuty(CP_PWM_PIN, 273);  // ปล่อยพัลส์ PWM 1 kHz (16A / Duty 26.6%)
                Serial.println("\n>>> ⚡ [SWITCH STATE] ตั้งค่าการปล่อยไฟเป็น STATE CC (PWM 1 kHz Active / กำลังชาร์จไฟ) <<<");
            } 
            else if (input.equalsIgnoreCase("CCC")) {
                currentTestState = "CCC";
                setPWMDuty(CP_PWM_PIN, 1023); // ดึงไฟตรงกลับเพื่อหยุดกระบวนการ
                Serial.println("\n>>> 🛑 [SWITCH STATE] ตั้งค่าการปล่อยไฟเป็น STATE CCC (ดึงสัญญาณกลับเป็น DC +12V / สั่งหยุดชาร์จ) <<<");
            }
            else {
                Serial.printf("\n⚠️ คำสั่งไม่ถูกต้อง: '%s' (กรุณาพิมพ์เฉพาะ A, B, C, CC, CCC)\n", input.c_str());
            }
        }
    }

    // 1. วนอ่านระดับแรงดัน Analog จากขา Output CP (GPIO 39) ความเร็วสูง
    int maxADC = 0;
    int minADC = 4095;
    for (int i = 0; i < 500; i++) {
        int val = analogRead(CP_ADC_PIN);
        if (val > maxADC) maxADC = val;
        if (val < minADC) minADC = val;
    }

    // 2. แปลงระดับแรงดันไฟฟ้าของ ADC (0.0V - 3.3V)
    float minVolt = (minADC * 3.3f) / 4095.0f;
    float maxVolt = (maxADC * 3.3f) / 4095.0f;
    float diffVolt = maxVolt - minVolt;

    // 3. ปริ้นท์ค่าเพื่อนำไปวิเคราะห์และทำเป็น Threshold ในโค้ดหลัก
    Serial.printf("[TEST MODE: %-3s] | [ADC] Min: %4d (%0.3fV) | Max: %4d (%0.3fV) | Diff: %0.3fV\n", 
                  currentTestState.c_str(), minADC, minVolt, maxADC, maxVolt, diffVolt);
    
    // คาดการณ์สเตทตามระดับแรงดันที่วัดได้จริง ณ ขณะนั้น
    if (maxVolt > 2.90f) {
        Serial.println("                    ➔ [LOG DETECTED] STATE A (Disconnected)");
    } else if (maxVolt > 2.05f) {
        Serial.println("                    ➔ [LOG DETECTED] STATE B (Connected)");
    } else if (maxVolt > 1.20f) {
        Serial.println("                    ➔ [LOG DETECTED] STATE C (Request / Charging)");
    } else {
        Serial.println("                    ➔ [LOG DETECTED] STATE E (Error / Short)");
    }

    Serial.println("--------------------------------------------------------------------------------");
    delay(500);
}

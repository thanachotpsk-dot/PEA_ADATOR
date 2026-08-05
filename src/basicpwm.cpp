#include <Arduino.h>
#include <WiFi.h>

#define CP_PWM_PIN    4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)

// เลือกพินตรวจวัดความต้านทานและแรงดันอนาล็อก (เลือกใช้อันใดอันหนึ่ง)
#define CP_ADC_PIN    39   // พินเริ่มแรก (Input-Only)
//#define CP_ADC_PIN    36   // พินทางเลือกถัดมา
//#define CP_ADC_PIN    34   // พินทางเลือกที่ 3 (แนะนำให้ทดสอบอันนี้ด้วยหากขาทั้งหมดโดน C กรองสัญญาณ)

const char* ssid = "ThPRUE";
const char* password = "12345678";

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

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== [Basic PWM & ADC Test Program] ===");

    // เชื่อมต่อ Wi-Fi (เพื่อตรวจสอบว่าบอร์ดบูตและเชื่อมเน็ตสำเร็จปกติ)
    Serial.print("Connecting to Wi-Fi SSID: ");
    Serial.println(ssid);
    WiFi.begin(ssid, password);
    
    int wifiTimeout = 0;
    while (WiFi.status() != WL_CONNECTED && wifiTimeout < 20) {
        delay(500);
        Serial.print(".");
        wifiTimeout++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\nCONNECTED to Wi-Fi!");
        Serial.print("IP Address: ");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println("\nFailed to connect to Wi-Fi (continue testing PWM)...");
    }

    // ตั้งความละเอียด ADC เป็น 12 บิต (0-4095)
    analogReadResolution(12);

    // เริ่มปล่อยสัญญาณ PWM (ความละเอียด 10 บิต ค่าช่วง 0-1023)
    initPWM(CP_PWM_PIN);
    
    // ตั้งค่า Duty Cycle 50% (512 จาก 1023) เพื่อให้ปล่อยคลื่นสี่เหลี่ยมสม่ำเสมอสำหรับการวัดสโคป
    setPWMDuty(CP_PWM_PIN, 512); 
    
    Serial.println(">>> 1. Start generating 1 kHz PWM (50% Duty Cycle) on GPIO 4 <<<");
    Serial.printf(">>> 2. Reading analog voltage on GPIO %d <<<\n\n", CP_ADC_PIN);
}

void loop() {
    // อ่านค่าดิบจาก ADC (0-4095)
    int rawADC = analogRead(CP_ADC_PIN);
    
    // แปลงค่าดิบเป็นระดับแรงดัน (0.0V - 3.3V)
    float voltage = (rawADC * 3.3) / 4095.0;
    
    // แสดงผลข้อมูลออกทาง Serial Monitor ทุก 1 วินาที
    Serial.printf("Time: %lu ms | GPIO %d Raw ADC: %4d | Voltage: %.3f V\n", 
                  millis(), CP_ADC_PIN, rawADC, voltage);
                  
    delay(1000);
}

#include <Arduino.h>

#define CP_INPUT_PIN   34  // input_cp_sense -> GPIO 34
#define CP_OUTPUT_PIN  39  // output_cp_sense -> GPIO 39

// พินสำหรับหลอกบอร์ดชาร์จฝั่งรถยนต์ (สวิตช์ MOSFET)
#define VEHICLE_SIM_B_PIN  22   // คุม MOSFET 2.7kΩ (R2700) -> พิน 22
#define VEHICLE_SIM_C_PIN  19   // คุม MOSFET 1.3kΩ (R1300) -> พิน 19

char currentSimState = '1'; // บันทึกสถานะการจำลองปัจจุบัน ('1', '2', '4')

void setup() {
    Serial.begin(115200);
    delay(1000);
    
    // ตั้งความละเอียด ADC เป็น 12 บิต (0-4095)
    analogReadResolution(12);
    
    // ตั้งค่าพินเป็นอินพุต
    pinMode(CP_INPUT_PIN, INPUT);
    pinMode(CP_OUTPUT_PIN, INPUT);

    // ตั้งค่าพินควบคุมวงจรจำลองรถเป็นเอาท์พุต
    pinMode(VEHICLE_SIM_B_PIN, OUTPUT);
    pinMode(VEHICLE_SIM_C_PIN, OUTPUT);
    
    // เริ่มต้นที่ State 1 (ลอยตัวต้านทานทั้งหมด - G22 OFF, G19 OFF)
    digitalWrite(VEHICLE_SIM_B_PIN, LOW);
    digitalWrite(VEHICLE_SIM_C_PIN, LOW);

    Serial.println("\n=======================================================");
    Serial.println("🔍 เริ่มระบบตรวจวัดแรงดัน Input CP (GPIO 34) & Output CP (GPIO 39)");
    Serial.println("⌨️ พิมพ์ตัวเลขเพื่อสั่งงาน:");
    Serial.println("   '1' = G22 OFF, G19 OFF");
    Serial.println("   '2' = G22 ON,  G19 OFF");
    Serial.println("   '4' = G22 ON,  G19 ON");
    Serial.println("=======================================================");
}

void loop() {
    // ตรวจจับการป้อนคำสั่งผ่าน Serial Monitor
    if (Serial.available() > 0) {
        char ch = Serial.read();
        
        // กรองการเว้นวรรคหรือขึ้นบรรทัดใหม่
        if (ch == '1') {
            currentSimState = '1';
            digitalWrite(VEHICLE_SIM_B_PIN, LOW);
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
            Serial.println("\n>>> [SWITCH STATE 1] G22 OFF (LOW), G19 OFF (LOW) <<<");
        } else if (ch == '2') {
            currentSimState = '2';
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
            Serial.println("\n>>> [SWITCH STATE 2] G22 ON (HIGH), G19 OFF (LOW) <<<");
        } else if (ch == '4') {
            currentSimState = '4';
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, HIGH);
            Serial.println("\n>>> [SWITCH STATE 4] G22 ON (HIGH), G19 ON (HIGH) <<<");
        }
    }

    // 1. อ่านค่าแรงดัน Analog แบบความเร็วสูงเพื่อตรวจหาช่วงบวกสูงสุดและลบต่ำสุด (ฝั่ง Input CP)
    int maxADC = 0;
    int minADC = 4095;
    for (int i = 0; i < 500; i++) {
        int val = analogRead(CP_INPUT_PIN);
        if (val > maxADC) maxADC = val;
        if (val < minADC) minADC = val;
    }
    float minVolt = (minADC * 3.3f) / 4095.0f;
    float maxVolt = (maxADC * 3.3f) / 4095.0f;
    float diffVolt = maxVolt - minVolt;

    // อ่านค่าแรงดันฝั่ง Output CP (GPIO 39)
    int outVal = analogRead(CP_OUTPUT_PIN);
    float outVolt = (outVal * 3.3f) / 4095.0f;
 
    // 2. วัดความยาวพัลส์ดิจิทัลเพื่อทดสอบการตรวจหาความถี่ / Duty Cycle
    unsigned long highDuration = pulseIn(CP_INPUT_PIN, HIGH, 2000); // หน่วยไมโครวินาที
    unsigned long lowDuration = pulseIn(CP_INPUT_PIN, LOW, 2000);   // หน่วยไมโครวินาที
    unsigned long period = highDuration + lowDuration;
    
    // 3. แสดงผลออกทาง Serial Monitor
    const char* r2700_state = (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) ? "ON" : "OFF";
    const char* r1300_state = (digitalRead(VEHICLE_SIM_C_PIN) == HIGH) ? "ON" : "OFF";

    Serial.printf("[CMD: %c] | R2700 (G22): %s | R1300 (G19): %s | [Input CP (G34)] Min: %4d (%0.2fV), Max: %4d (%0.2fV), Diff: %0.2fV | [Output CP (G39)]: %0.2fV\n", 
                  currentSimState, r2700_state, r1300_state, minADC, minVolt, maxADC, maxVolt, diffVolt, outVolt);
                  
    if (period > 800 && period < 1200) {
        float dutyPercent = ((float)highDuration / period) * 100.0f;
        Serial.printf("                    ➔ [Input CP DIGITAL] HIGH: %4lu us | LOW: %4lu us | Duty: %5.1f%%\n",
                      highDuration, lowDuration, dutyPercent);
    } else {
        Serial.println("                    ➔ [Input CP DIGITAL] สัญญาณนิ่ง (DC Constant หรือไม่ได้ต่อตู้หลัก)");
    }
    
    Serial.println("--------------------------------------------------------------------------------");
    delay(500);
}

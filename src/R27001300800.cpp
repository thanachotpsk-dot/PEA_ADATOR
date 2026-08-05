#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>

#define VEHICLE_SIM_B_PIN  22   // คุม MOSFET 2.7kΩ (สเตท B)
#define VEHICLE_SIM_C_PIN  19   // คุม MOSFET 1.3kΩ (สเตท C)

WebServer server(80);

bool state22 = false;
bool state19 = false;

// HTML หน้าควบคุมสวิตช์แบบแมนนวล ออกแบบแนว Premium Dark Mode
const char html_page[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="th">
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>PEA Simulator Manual Controller</title>
    <link href="https://fonts.googleapis.com/css2?family=Outfit:wght@300;400;600;800&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-color: #0b0f19;
            --card-bg: rgba(17, 25, 40, 0.75);
            --border-color: rgba(255, 255, 255, 0.1);
            --text-color: #f3f4f6;
            --accent-blue: #3b82f6;
            --accent-green: #10b981;
            --accent-red: #ef4444;
        }
        body {
            background-color: var(--bg-color);
            background-image: radial-gradient(at 50% 50%, rgba(59, 130, 246, 0.15) 0, transparent 80%);
            color: var(--text-color);
            font-family: 'Outfit', sans-serif;
            min-height: 100vh;
            display: flex;
            align-items: center;
            justify-content: center;
            margin: 0;
            padding: 20px;
        }
        .container {
            width: 100%;
            max-width: 450px;
            background: var(--card-bg);
            backdrop-filter: blur(12px);
            border: 1px solid var(--border-color);
            border-radius: 24px;
            padding: 30px;
            box-shadow: 0 20px 40px rgba(0, 0, 0, 0.5);
            text-align: center;
        }
        h1 {
            font-size: 24px;
            font-weight: 800;
            background: linear-gradient(135deg, #60a5fa, #34d399);
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
            margin-bottom: 5px;
        }
        .subtitle {
            font-size: 13px;
            color: #9ca3af;
            margin-bottom: 25px;
        }
        .btn-grid {
            display: grid;
            grid-template-columns: 1fr;
            gap: 20px;
            margin-bottom: 20px;
        }
        .btn-card {
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid rgba(255, 255, 255, 0.05);
            border-radius: 20px;
            padding: 20px;
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 15px;
        }
        .btn-title {
            font-size: 16px;
            font-weight: 600;
        }
        .status-indicator {
            font-size: 14px;
            padding: 4px 12px;
            border-radius: 10px;
            font-weight: 600;
        }
        .status-off {
            background: rgba(239, 68, 68, 0.15);
            color: var(--accent-red);
            border: 1px solid rgba(239, 68, 68, 0.3);
        }
        .status-on {
            background: rgba(16, 185, 129, 0.15);
            color: var(--accent-green);
            border: 1px solid rgba(16, 185, 129, 0.3);
        }
        .control-btns {
            display: flex;
            gap: 10px;
            width: 100%;
        }
        button {
            flex: 1;
            padding: 12px;
            border: none;
            border-radius: 12px;
            font-size: 14px;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.2s;
        }
        .btn-on {
            background: var(--accent-green);
            color: #000;
        }
        .btn-on:hover {
            box-shadow: 0 0 15px rgba(16, 185, 129, 0.4);
        }
        .btn-off {
            background: #374151;
            color: #fff;
        }
        .btn-off:hover {
            background: #4b5563;
        }
        .state-summary {
            background: rgba(59, 130, 246, 0.05);
            border: 1px solid rgba(59, 130, 246, 0.15);
            border-radius: 16px;
            padding: 15px;
            margin-top: 25px;
            font-size: 14px;
        }
    </style>
</head>
<body>
    <div class="container">
        <h1>PEA SIM Controller</h1>
        <div class="subtitle">ระบบทดสอบสัญญาณหลอกเครื่องชาร์จ</div>
        
        <div class="btn-grid">
            <!-- GPIO 22 Card -->
            <div class="btn-card">
                <div class="btn-title">GPIO 22 (ตัวต้านทาน 2.7 k&Omega;)</div>
                <div id="status22" class="status-indicator status-off">OFF</div>
                <div class="control-btns">
                    <button class="btn-on" onclick="setPin(22, 1)">ON</button>
                    <button class="btn-off" onclick="setPin(22, 0)">OFF</button>
                </div>
            </div>

            <!-- GPIO 19 Card -->
            <div class="btn-card">
                <div class="btn-title">GPIO 19 (ตัวต้านทาน 1.3 k&Omega;)</div>
                <div id="status19" class="status-indicator status-off">OFF</div>
                <div class="control-btns">
                    <button class="btn-on" onclick="setPin(19, 1)">ON</button>
                    <button class="btn-off" onclick="setPin(19, 0)">OFF</button>
                </div>
            </div>
        </div>

        <div class="state-summary">
            <strong>สถานะหลอกปัจจุบัน:</strong> <span id="sim-state">STATE A (ลอยตัว)</span>
        </div>
    </div>

    <script>
        function setPin(pin, state) {
            fetch('/set_pin?pin=' + pin + '&state=' + state)
                .then(response => response.json())
                .then(data => {
                    updateUI(data);
                });
        }

        function updateUI(data) {
            // อัปเดตสถานะป้ายไฟของ GPIO 22
            const s22 = document.getElementById('status22');
            if (data.pin22) {
                s22.innerText = "ON (ต่อ R 2.7k)";
                s22.className = "status-indicator status-on";
            } else {
                s22.innerText = "OFF (ลอยขา)";
                s22.className = "status-indicator status-off";
            }

            // อัปเดตสถานะป้ายไฟของ GPIO 19
            const s19 = document.getElementById('status19');
            if (data.pin19) {
                s19.innerText = "ON (ต่อ R 1.3k)";
                s19.className = "status-indicator status-on";
            } else {
                s19.innerText = "OFF (ลอยขา)";
                s19.className = "status-indicator status-off";
            }

            // วิเคราะห์และอัปเดตสเตทจำลองที่หลอกส่งออกไป
            const simState = document.getElementById('sim-state');
            if (!data.pin22 && !data.pin19) {
                simState.innerText = "STATE A (ไม่มีรถต่อ / +12V)";
                simState.style.color = '#9ca3af';
            } else if (data.pin22 && !data.pin19) {
                simState.innerText = "STATE B (เสียบสายรอชาร์จ / +9V)";
                simState.style.color = '#fbbf24';
            } else if (data.pin22 && data.pin19) {
                simState.innerText = "STATE C (ขอดึงชาร์จไฟ / +6V)";
                simState.style.color = '#60a5fa';
            } else if (!data.pin22 && data.pin19) {
                simState.innerText = "STATE พิเศษ (ต่อเฉพาะ 1.3k - ไม่ควรใช้ปกติ)";
                simState.style.color = '#ef4444';
            }
        }

        // เรียกตรวจสอบสถานะอัปเดต UI ทุกๆ 1 วินาที
        setInterval(() => {
            fetch('/status')
                .then(response => response.json())
                .then(data => updateUI(data));
        }, 1000);
    </script>
</body>
</html>
)rawliteral";

void handleRoot() {
    server.send_P(200, "text/html", html_page);
}

void handleStatus() {
    String json = "{\"pin22\":" + String(state22 ? "true" : "false") + 
                  ",\"pin19\":" + String(state19 ? "true" : "false") + "}";
    server.send(200, "application/json", json);
}

void handleSetPin() {
    if (server.hasArg("pin") && server.hasArg("state")) {
        int pin = server.arg("pin").toInt();
        int val = server.arg("state").toInt();
        bool state = (val == 1);
        
        if (pin == 22) {
            state22 = state;
            digitalWrite(VEHICLE_SIM_B_PIN, state ? HIGH : LOW);
            Serial.printf(">>> ตั้งค่า GPIO 22 (2.7k) เป็น %s <<<\n", state ? "HIGH" : "LOW");
        } else if (pin == 19) {
            state19 = state;
            digitalWrite(VEHICLE_SIM_C_PIN, state ? HIGH : LOW);
            Serial.printf(">>> ตั้งค่า GPIO 19 (1.3k) เป็น %s <<<\n", state ? "HIGH" : "LOW");
        }
        
        handleStatus();
        return;
    }
    server.send(400, "text/plain", "Bad Request");
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=======================================================");
    Serial.println("🚗 เริ่มต้นโปรแกรมทดสอบแมนนวลจำลองรถหลอกเครื่องชาร์จ (R27001300800)");
    Serial.println("=======================================================");

    pinMode(VEHICLE_SIM_B_PIN, OUTPUT);
    pinMode(VEHICLE_SIM_C_PIN, OUTPUT);
    
    // ตั้งต้นให้ลอยตัวสเตท A
    digitalWrite(VEHICLE_SIM_B_PIN, LOW);
    digitalWrite(VEHICLE_SIM_C_PIN, LOW);

    WiFi.begin("ThPRUE", "12345678");
    Serial.println("📡 กำลังเชื่อมต่อ Wi-Fi SSID: ThPRUE...");
    int timeout = 0;
    while (WiFi.status() != WL_CONNECTED && timeout < 20) {
        delay(500);
        Serial.print(".");
        timeout++;
    }
    
    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\n✅ เชื่อมต่อ Wi-Fi สำเร็จ!");
        Serial.print("🌐 IP สำหรับเข้าคุมแมนนวลผ่านหน้าเว็บ: http://");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println("\n❌ ไม่สามารถเชื่อมต่อ Wi-Fi ได้");
    }

    server.on("/", handleRoot);
    server.on("/status", handleStatus);
    server.on("/set_pin", handleSetPin);
    server.begin();
    
    Serial.println("💻 เว็บเซิร์ฟเวอร์ควบคุมแมนนวลสแตนด์บายพร้อมแล้ว!");
}

void loop() {
    server.handleClient();
    delay(10);
}

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <PZEM004Tv30.h>

#define CP_PWM_PIN    4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)
#define CP_ADC_PIN    39   // พินอ่านค่าแรงดัน CP (Input-Only) -- Removed to prevent short circuit
//#define CP_ADC_PIN    36   // ย้ายมาใช้พิน 36 (หรือ 34) แทนพิน 39 ที่ช็อต

// พินสำหรับหลอกบอร์ดชาร์จฝั่งรถยนต์ (สวิตช์ MOSFET)
#define VEHICLE_SIM_B_PIN  22   // คุม MOSFET 2.7kΩ (สเตท B)
#define VEHICLE_SIM_C_PIN  19   // คุม MOSFET 1.3kΩ (สเตท C)

// พินสื่อสารสำหรับ PZEM-004T v3.0
#define PZEM_RX_PIN   14
#define PZEM_TX_PIN   13

// อ็อบเจกต์ PZEM-004T โดยใช้ HardwareSerial 2
PZEM004Tv30 pzem(Serial2, PZEM_RX_PIN, PZEM_TX_PIN);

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
uint32_t    currentDutyVal = 273;  // 26.6% ของ 1023
float currentAmps = 16.0;

// ตัวแปรเก็บค่าแรงดันเฉลี่ยของ ADC สำหรับ Web Server ดึงไปแสดงผล
float minVoltGlobal = 0.0;
float maxVoltGlobal = 0.0;

// อ็อบเจกต์ WebServer พอร์ต 80
WebServer server(80);

// ตัวแปรเก็บสถานะการอนุญาตชาร์จผ่านเว็บ (เริ่มต้นที่ true เพื่อรองรับ Plug & Charge เป็นปกติ)
bool isChargingAllowed = false;

// ตัวแปรเก็บค่าจากโมดูล PZEM-004T
float pzemVoltage = 0.0;
float pzemCurrent = 0.0;
float pzemPower = 0.0;
float pzemEnergy = 0.0;
float pzemFrequency = 0.0;
float pzemPF = 0.0;
uint32_t lastPZEMReadTime = 0;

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

// โค้ดหน้าเว็บ Dashboard (HTML / CSS / JS) ออกแบบแนว Premium Dark Mode
const char html_page[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="th">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>PEA Smart EVSE Control Dashboard</title>
    <link href="https://fonts.googleapis.com/css2?family=Outfit:wght@300;400;600;800&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-color: #0b0f19;
            --card-bg: rgba(17, 25, 40, 0.75);
            --border-color: rgba(255, 255, 255, 0.1);
            --text-color: #f3f4f6;
            --accent-green: #10b981;
            --accent-yellow: #f59e0b;
            --accent-blue: #3b82f6;
            --accent-orange: #f97316;
            --accent-red: #ef4444;
        }
        * {
            box-sizing: border-box;
            margin: 0;
            padding: 0;
            font-family: 'Outfit', sans-serif;
            -webkit-tap-highlight-color: transparent;
        }
        body {
            background-color: var(--bg-color);
            background-image: 
                radial-gradient(at 0% 0%, rgba(59, 130, 246, 0.15) 0, transparent 50%),
                radial-gradient(at 100% 100%, rgba(16, 185, 129, 0.1) 0, transparent 50%);
            background-attachment: fixed;
            color: var(--text-color);
            min-height: 100vh;
            display: flex;
            flex-direction: column;
            align-items: center;
            justify-content: center;
            padding: 20px;
        }
        .container {
            width: 100%;
            max-width: 600px;
            background: var(--card-bg);
            backdrop-filter: blur(12px);
            -webkit-backdrop-filter: blur(12px);
            border: 1px solid var(--border-color);
            border-radius: 24px;
            padding: 30px;
            box-shadow: 0 20px 40px rgba(0, 0, 0, 0.5);
        }
        header {
            text-align: center;
            margin-bottom: 25px;
        }
        header h1 {
            font-size: 28px;
            font-weight: 800;
            background: linear-gradient(135deg, #60a5fa, #34d399);
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
            margin-bottom: 5px;
        }
        header p {
            color: #9ca3af;
            font-size: 14px;
        }
        .status-card {
            background: rgba(255, 255, 255, 0.03);
            border: 1px solid rgba(255, 255, 255, 0.05);
            border-radius: 20px;
            padding: 20px;
            display: flex;
            align-items: center;
            gap: 20px;
            margin-bottom: 25px;
        }
        .status-glow {
            width: 56px;
            height: 56px;
            border-radius: 50%;
            background: radial-gradient(circle at 30% 30%, #ffffff 0%, #9ca3af 70%, #4b5563 100%);
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.4), inset 0 -3px 6px rgba(0, 0, 0, 0.5), 0 0 15px rgba(156, 163, 175, 0.5);
            transition: all 0.5s cubic-bezier(0.4, 0, 0.2, 1);
            flex-shrink: 0;
        }
        .state-A { 
            background: radial-gradient(circle at 30% 30%, #a7f3d0 0%, var(--accent-green) 70%, #065f46 100%); 
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.5), inset 0 -3px 6px rgba(0, 0, 0, 0.4), 0 0 30px var(--accent-green); 
            animation: pulse 2s infinite; 
        }
        .state-B { 
            background: radial-gradient(circle at 30% 30%, #fef08a 0%, var(--accent-yellow) 70%, #854d0e 100%); 
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.5), inset 0 -3px 6px rgba(0, 0, 0, 0.4), 0 0 30px var(--accent-yellow); 
            animation: pulse 2s infinite; 
        }
        .state-C { 
            background: radial-gradient(circle at 30% 30%, #bfdbfe 0%, var(--accent-blue) 70%, #1e3a8a 100%); 
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.5), inset 0 -3px 6px rgba(0, 0, 0, 0.4), 0 0 40px var(--accent-blue); 
            animation: pulse 1.5s infinite; 
        }
        .state-O { 
            background: radial-gradient(circle at 30% 30%, #fed7aa 0%, var(--accent-orange) 70%, #7c2d12 100%); 
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.5), inset 0 -3px 6px rgba(0, 0, 0, 0.4), 0 0 30px var(--accent-orange); 
            animation: flash 1s infinite alternate; 
        }
        .state-R { 
            background: radial-gradient(circle at 30% 30%, #fecaca 0%, var(--accent-red) 70%, #7f1d1d 100%); 
            box-shadow: inset 0 3px 6px rgba(255, 255, 255, 0.5), inset 0 -3px 6px rgba(0, 0, 0, 0.4), 0 0 35px var(--accent-red); 
            animation: flash 0.6s infinite alternate; 
        }

        @keyframes pulse {
            0% { transform: scale(0.95); opacity: 0.8; }
            50% { transform: scale(1.05); opacity: 1; }
            100% { transform: scale(0.95); opacity: 0.8; }
        }
        @keyframes flash {
            0% { opacity: 0.3; transform: scale(0.9); }
            100% { opacity: 1; transform: scale(1.05); }
        }
        @keyframes spin-glow {
            0% { transform: rotate(0deg) scale(0.98); filter: hue-rotate(0deg); }
            50% { transform: rotate(180deg) scale(1.05); }
            100% { transform: rotate(360deg) scale(0.98); filter: hue-rotate(360deg); }
        }
        .status-info {
            flex-grow: 1;
        }
        .status-title {
            font-size: 13px;
            color: #9ca3af;
            text-transform: uppercase;
            letter-spacing: 1px;
        }
        .status-value {
            font-size: 17px;
            font-weight: 600;
            margin-top: 2px;
        }
        .relay-badge {
            padding: 6px 14px;
            border-radius: 12px;
            font-size: 12px;
            font-weight: 600;
            text-transform: uppercase;
            letter-spacing: 0.5px;
        }
        .relay-on { background: rgba(59, 130, 246, 0.15); color: #60a5fa; border: 1px solid rgba(59, 130, 246, 0.3); }
        .relay-off { background: rgba(255, 255, 255, 0.05); color: #9ca3af; border: 1px solid rgba(255, 255, 255, 0.1); }

        .metrics-grid {
            display: grid;
            grid-template-columns: repeat(3, 1fr);
            gap: 15px;
            margin-bottom: 25px;
        }
        .metric-box {
            background: rgba(255, 255, 255, 0.02);
            border: 1px solid rgba(255, 255, 255, 0.05);
            border-radius: 16px;
            padding: 15px;
            text-align: center;
        }
        .metric-label {
            font-size: 11px;
            color: #9ca3af;
            text-transform: uppercase;
            letter-spacing: 0.5px;
            margin-bottom: 4px;
        }
        .metric-val {
            font-size: 18px;
            font-weight: 600;
        }
        .control-section {
            margin-top: 10px;
        }
        .section-title {
            font-size: 14px;
            color: #9ca3af;
            margin-bottom: 12px;
            font-weight: 600;
            letter-spacing: 0.5px;
        }
        .buttons-grid {
            display: grid;
            grid-template-columns: repeat(4, 1fr);
            gap: 12px;
        }
        .btn {
            background: rgba(255, 255, 255, 0.03);
            border: 1px solid rgba(255, 255, 255, 0.08);
            border-radius: 16px;
            color: var(--text-color);
            padding: 18px 10px;
            font-size: 15px;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 5px;
        }
        .btn span {
            font-size: 10px;
            color: #9ca3af;
            font-weight: 400;
        }
        .btn:hover {
            background: rgba(255, 255, 255, 0.08);
            transform: translateY(-2px);
        }
        .btn.active-10A { border-color: var(--accent-red); box-shadow: 0 0 15px rgba(239, 68, 68, 0.4); background: rgba(239, 68, 68, 0.1); color: #fca5a5; }
        .btn.active-16A { border-color: var(--accent-yellow); box-shadow: 0 0 15px rgba(245, 158, 11, 0.4); background: rgba(245, 158, 11, 0.1); color: #fde047; }
        .btn.active-32A { border-color: var(--accent-green); box-shadow: 0 0 15px rgba(16, 185, 129, 0.4); background: rgba(16, 185, 129, 0.1); color: #6ee7b7; }
        .btn.active-40A { border-color: var(--accent-blue); box-shadow: 0 0 15px rgba(59, 130, 246, 0.4); background: rgba(59, 130, 246, 0.1); color: #93c5fd; }

        .btn-ctrl {
            background: rgba(255, 255, 255, 0.03);
            border: 1px solid rgba(255, 255, 255, 0.08);
            border-radius: 16px;
            color: var(--text-color);
            padding: 15px 10px;
            font-size: 15px;
            font-weight: 600;
            cursor: pointer;
            transition: all 0.3s cubic-bezier(0.4, 0, 0.2, 1);
            text-align: center;
            display: flex;
            justify-content: center;
            align-items: center;
        }
        .btn-ctrl:hover {
            background: rgba(255, 255, 255, 0.08);
            transform: translateY(-2px);
        }
        .btn-ctrl.active-start {
            border-color: var(--accent-green);
            box-shadow: 0 0 15px rgba(16, 185, 129, 0.4);
            background: rgba(16, 185, 129, 0.15);
            color: #6ee7b7;
        }
        .btn-ctrl.active-stop {
            border-color: var(--accent-red);
            color: #fca5a5;
        }

        footer {
            margin-top: 25px;
            text-align: center;
            font-size: 11px;
            color: #6b7280;
        }
    </style>
</head>
<body>
    <div class="container">
        <header>
            <h1>PEA Smart EVSE</h1>
            <p>ระบบควบคุมเครื่องชาร์จรถไฟฟ้าอัจฉริยะ (Wi-Fi Mode)</p>
        </header>

        <div class="status-card">
            <div id="orb" class="status-glow"></div>
            <div class="status-info">
                <div class="status-title">สถานะระบบปัจจุบัน</div>
                <div id="state-text" class="status-value">กำลังตรวจสอบ...</div>
            </div>
            <div id="sim-ev-badge" class="relay-badge relay-off" style="margin-right: 5px;">SIM CAR: A</div>
            <div id="relay-badge" class="relay-badge relay-off">OFF</div>
        </div>

        <div class="metrics-grid">
            <div class="metric-box">
                <div class="metric-label">แรงดันสูงสุด (Max)</div>
                <div id="v-max" class="metric-val">0.00V</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">แรงดันต่ำสุด (Min)</div>
                <div id="v-min" class="metric-val">0.00V</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">ผลต่าง (Diff)</div>
                <div id="v-diff" class="metric-val">0.00V</div>
            </div>
        </div>

        <div class="section-title">ข้อมูลพลังงานไฟฟ้า (PZEM-004T Meter)</div>
        <div class="metrics-grid" style="grid-template-columns: repeat(3, 1fr); margin-bottom: 15px;">
            <div class="metric-box">
                <div class="metric-label">แรงดันไฟฟ้า (AC Voltage)</div>
                <div id="pzem-v" class="metric-val">0.0 V</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">กระแสใช้งานจริง (Current)</div>
                <div id="pzem-i" class="metric-val">0.00 A</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">กำลังไฟฟ้า (Active Power)</div>
                <div id="pzem-p" class="metric-val">0.0 W</div>
            </div>
        </div>
        <div class="metrics-grid" style="grid-template-columns: repeat(3, 1fr); margin-bottom: 25px;">
            <div class="metric-box">
                <div class="metric-label">หน่วยไฟสะสม (Energy)</div>
                <div id="pzem-e" class="metric-val">0.000 kWh</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">ความถี่ไฟฟ้า (Frequency)</div>
                <div id="pzem-f" class="metric-val">0.0 Hz</div>
            </div>
            <div class="metric-box">
                <div class="metric-label">เพาเวอร์แฟคเตอร์ (Power Factor)</div>
                <div id="pzem-pf" class="metric-val">0.00</div>
            </div>
        </div>

        <!-- แท็บควบคุมการชาร์จ เริ่มต้น / หยุดชาร์จ -->
        <div id="charging-control-section" class="control-section" style="margin-bottom: 25px;">
            <div class="section-title">ควบคุมการชาร์จ <span id="ctrl-hint" style="font-size: 11px; color: #f59e0b; font-weight: normal; margin-left: 5px;">(กรุณาเชื่อมต่อสายชาร์จกับรถ)</span></div>
            <div id="ctrl-buttons-grid" class="buttons-grid" style="grid-template-columns: repeat(2, 1fr); pointer-events: none; opacity: 0.35; transition: all 0.3s ease;">
                <button id="btn-start" class="btn-ctrl" onclick="setCharging(true)">
                    <span>⚡ เริ่มชาร์จ (Start)</span>
                </button>
                <button id="btn-stop" class="btn-ctrl" onclick="setCharging(false)">
                    <span>🛑 หยุดชาร์จ (Stop)</span>
                </button>
            </div>
        </div>

        <div class="control-section">
            <div class="section-title">ปรับพิกัดกระแสชาร์จ (PWM Current Limit)</div>
            <div class="buttons-grid">
                <button id="btn-10" class="btn" onclick="setLimit(10)">10.0 A<span>16.7% Duty</span></button>
                <button id="btn-16" class="btn" onclick="setLimit(16)">16.0 A<span>26.6% Duty</span></button>
                <button id="btn-32" class="btn" onclick="setLimit(32)">32.0 A<span>53.3% Duty</span></button>
                <button id="btn-40" class="btn" onclick="setLimit(40)">40.0 A<span>66.6% Duty</span></button>
            </div>
        </div>

        <footer>
            PEA EVSE Controller • Wi-Fi Online Mode
        </footer>
    </div>

    <script>
        function updateStatus() {
            fetch('/status')
                .then(response => response.json())
                .then(data => {
                    document.getElementById('v-max').innerText = data.maxVolt.toFixed(2) + 'V';
                    document.getElementById('v-min').innerText = data.minVolt.toFixed(2) + 'V';
                    document.getElementById('v-diff').innerText = data.diffVolt.toFixed(2) + 'V';

                    // อัปเดตข้อมูล PZEM-004T
                    document.getElementById('pzem-v').innerText = data.pzemV.toFixed(1) + ' V';
                    document.getElementById('pzem-i').innerText = data.pzemI.toFixed(2) + ' A';
                    document.getElementById('pzem-p').innerText = data.pzemW.toFixed(1) + ' W';
                    document.getElementById('pzem-e').innerText = data.pzemWh.toFixed(3) + ' kWh';
                    document.getElementById('pzem-f').innerText = data.pzemHz.toFixed(1) + ' Hz';
                    document.getElementById('pzem-pf').innerText = data.pzemPF.toFixed(2);

                    let stateName = data.state;
                    let thName = stateName;
                    let orbClass = '';

                    if (stateName.includes("STATE A")) {
                        thName = "STATE A (สแตนด์บาย - รอเชื่อมต่อ)";
                        orbClass = "state-A";
                    } else if (stateName.includes("STATE B") && stateName.includes("DIODE")) {
                        thName = "STATE B [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
                        orbClass = "state-O";
                    } else if (stateName.includes("STATE B")) {
                        thName = "STATE B (เสียบสายแล้ว - รอสั่งชาร์จ)";
                        orbClass = "state-B";
                    } else if (stateName.includes("STATE C") && stateName.includes("DIODE")) {
                        thName = "STATE C [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
                        orbClass = "state-O";
                    } else if (stateName.includes("STATE C")) {
                        thName = "STATE C (กำลังชาร์จไฟ - จ่ายพลังงาน) ⚡";
                        orbClass = "state-C";
                    } else if (stateName.includes("STATE E")) {
                        thName = "STATE E [สายช็อตลงดิน / ลัดวงจร!] ❌";
                        orbClass = "state-R";
                    }

                    document.getElementById('state-text').innerText = thName;

                    let orb = document.getElementById('orb');
                    orb.className = 'status-glow ' + orbClass;

                    let relayBadge = document.getElementById('relay-badge');
                    if (data.relay) {
                        relayBadge.innerText = 'ON';
                        relayBadge.className = 'relay-badge relay-on';
                    } else {
                        relayBadge.innerText = 'OFF';
                        relayBadge.className = 'relay-badge relay-off';
                    }

                    let simEvBadge = document.getElementById('sim-ev-badge');
                    if (simEvBadge && data.simEV) {
                        simEvBadge.innerText = 'SIM CAR: ' + data.simEV;
                        if (data.simEV === 'A') {
                            simEvBadge.className = 'relay-badge relay-off';
                            simEvBadge.style.background = 'rgba(255, 255, 255, 0.05)';
                            simEvBadge.style.color = '#9ca3af';
                            simEvBadge.style.border = '1px solid rgba(255, 255, 255, 0.1)';
                        } else if (data.simEV === 'B') {
                            simEvBadge.className = 'relay-badge';
                            simEvBadge.style.background = 'rgba(245, 158, 11, 0.15)';
                            simEvBadge.style.color = '#fbbf24';
                            simEvBadge.style.border = '1px solid rgba(245, 158, 11, 0.3)';
                        } else if (data.simEV === 'C') {
                            simEvBadge.className = 'relay-badge';
                            simEvBadge.style.background = 'rgba(59, 130, 246, 0.15)';
                            simEvBadge.style.color = '#60a5fa';
                            simEvBadge.style.border = '1px solid rgba(59, 130, 246, 0.3)';
                        }
                    }

                    let activeAmp = data.limitAmps;
                    document.querySelectorAll('.btn').forEach(btn => btn.className = 'btn');
                    if (activeAmp == 10) document.getElementById('btn-10').className = 'btn active-10A';
                    else if (activeAmp == 16) document.getElementById('btn-16').className = 'btn active-16A';
                    else if (activeAmp == 32) document.getElementById('btn-32').className = 'btn active-32A';
                    else if (activeAmp == 40) document.getElementById('btn-40').className = 'btn active-40A';

                    // ตรวจจับสถานะการเชื่อมต่อและข้อผิดพลาด
                    let isStateA = stateName.includes("STATE A");
                    let isStateB = stateName.includes("STATE B") && !stateName.includes("DIODE");
                    let isStateC = stateName.includes("STATE C") && !stateName.includes("DIODE");
                    let isFault = stateName.includes("DIODE") || stateName.includes("STATE E");
                    let isAllowed = data.allow;

                    let btnStart = document.getElementById('btn-start');
                    let btnStop = document.getElementById('btn-stop');
                    let ctrlButtonsGrid = document.getElementById('ctrl-buttons-grid');
                    let ctrlHint = document.getElementById('ctrl-hint');

                    btnStart.className = 'btn-ctrl';
                    btnStop.className = 'btn-ctrl';

                    if (isStateA || isFault) {
                        // ไม่ได้ต่อรถ หรือเกิดข้อผิดพลาด: ปิดปุ่มทั้งหมดและแสดงคำแนะนำ
                        ctrlButtonsGrid.style.pointerEvents = 'none';
                        ctrlButtonsGrid.style.opacity = '0.35';
                        if (isStateA) {
                            ctrlHint.innerText = "(กรุณาเชื่อมต่อสายชาร์จกับรถ)";
                        } else {
                            ctrlHint.innerText = "(ระบบตรวจพบข้อผิดพลาด กรุณาแก้ไขก่อนชาร์จ)";
                        }
                        ctrlHint.style.display = 'inline';

                        btnStart.style.pointerEvents = 'none';
                        btnStart.style.opacity = '0.35';
                        btnStop.style.pointerEvents = 'none';
                        btnStop.style.opacity = '0.35';
                    } else {
                        // มีรถเชื่อมต่ออยู่ (State B หรือ State C ปกติ)
                        ctrlButtonsGrid.style.pointerEvents = 'auto';
                        ctrlButtonsGrid.style.opacity = '1';
                        ctrlHint.style.display = 'none';

                        if (isAllowed) {
                            // อนุญาตการชาร์จแล้ว: กดปุ่ม Stop ได้เท่านั้น
                            btnStart.style.pointerEvents = 'none';
                            btnStart.style.opacity = '0.35';
                            btnStop.style.pointerEvents = 'auto';
                            btnStop.style.opacity = '1';
                            btnStop.className = 'btn-ctrl active-stop';
                        } else {
                            // ยังไม่อนุญาตการชาร์จ:
                            // ปุ่ม Start จะสามารถกดได้ก็ต่อเมื่ออยู่ใน State B เท่านั้น
                            if (isStateB) {
                                btnStart.style.pointerEvents = 'auto';
                                btnStart.style.opacity = '1';
                                btnStart.className = 'btn-ctrl active-start';
                            } else {
                                btnStart.style.pointerEvents = 'none';
                                btnStart.style.opacity = '0.35';
                            }
                            btnStop.style.pointerEvents = 'none';
                            btnStop.style.opacity = '0.35';
                        }
                    }
                })
                .catch(err => console.error('Error fetching status:', err));
        }

        function setLimit(amps) {
            fetch('/set_limit?amps=' + amps)
                .then(response => response.json())
                .then(data => {
                    if (data.status === 'ok') {
                        updateStatus();
                    }
                });
        }

        function setCharging(allow) {
            fetch('/set_charging?allow=' + allow)
                .then(response => response.json())
                .then(data => {
                    if (data.status === 'ok') {
                        updateStatus();
                    }
                });
        }

        setInterval(updateStatus, 1000);
        updateStatus();
    </script>
</body>
</html>
)rawliteral";

// ฟังก์ชันส่งไฟล์หน้าเว็บ Dashboard ให้หน้าหลัก
void handleRoot() {
    server.send_P(200, "text/html", html_page);
}

// ฟังก์ชันส่งค่าพิกัดแรงดันปัจจุบันในรูปแบบ JSON
void handleStatus() {
    char json[350];
    const char* simEVState = "A";
    if (currentState != STATE_A) {
    simEVState = (digitalRead(VEHICLE_SIM_C_PIN) == HIGH) ? "C" : "B";
    }
    bool virtualRelay = isChargingAllowed && (currentState == STATE_C_NORMAL);
    snprintf(json, sizeof(json),
        "{\"state\":\"%s\",\"minVolt\":%.2f,\"maxVolt\":%.2f,\"diffVolt\":%.2f,\"limitAmps\":%.1f,\"dutyPercent\":%.1f,\"relay\":%s,\"allow\":%s,\"simEV\":\"%s\",\"pzemV\":%.1f,\"pzemI\":%.2f,\"pzemW\":%.1f,\"pzemWh\":%.3f,\"pzemHz\":%.1f,\"pzemPF\":%.2f}",
        stateToString(currentState),
        minVoltGlobal, maxVoltGlobal, (maxVoltGlobal - minVoltGlobal),
        currentAmps, (currentDutyVal * 100.0) / 1023.0,
        virtualRelay ? "true" : "false",
        isChargingAllowed ? "true" : "false",
        simEVState,
        pzemVoltage, pzemCurrent, pzemPower, pzemEnergy, pzemFrequency, pzemPF
    );
    server.send(200, "application/json", json);
}

// ฟังก์ชันปรับกระแสชาร์จสั่งงานผ่านหน้าเว็บ
void handleSetLimit() {
    if (server.hasArg("amps")) {
        float amps = server.arg("amps").toFloat();
        bool valid = false;
        if (amps == 10.0) { currentDutyVal = 171; currentAmps = 10.0; valid = true; }
        else if (amps == 16.0) { currentDutyVal = 273; currentAmps = 16.0; valid = true; }
        else if (amps == 32.0) { currentDutyVal = 546; currentAmps = 32.0; valid = true; }
        else if (amps == 40.0) { currentDutyVal = 682; currentAmps = 40.0; valid = true; }

        if (valid) {
            if (currentState != STATE_A) {
                setPWMDuty(CP_PWM_PIN, currentDutyVal);
            }
            Serial.printf("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: ปรับพิกัดกระแสชาร์จเป็น %.1f A <<<\n", currentAmps);
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            return;
        }
    }
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid amps\"}");
}

// ฟังก์ชันเปิด/ปิดการชาร์จผ่านหน้าเว็บ
void handleSetCharging() {
    if (server.hasArg("allow")) {
        String allowVal = server.arg("allow");
        if (allowVal == "true") {
            isChargingAllowed = true;
            if (currentState != STATE_A) {
                setPWMDuty(CP_PWM_PIN, currentDutyVal); // ปล่อยคลื่น PWM ทันทีเมื่ออนุมัติ
                // สับตัวต้านทานจำลองสเตท C (ทั้ง B และ C ต่อลงกราวด์)
                digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                digitalWrite(VEHICLE_SIM_C_PIN, HIGH);
            }
            Serial.println("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: อนุญาตให้ชาร์จไฟ (เริ่มชาร์จ) <<<");
            Serial.println(">>> สับตัวต้านทานจำลองสเตท C (VEHICLE_SIM_B & C -> HIGH) <<<\n");
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            return;
        } else if (allowVal == "false") {
            isChargingAllowed = false;
            setPWMDuty(CP_PWM_PIN, 1023); // หยุดปล่อย PWM ทันที และจ่าย DC +12V กลับไป
            // คืนสถานะจำลองรถเป็น สเตท B (เสียบสายแต่ไม่ชาร์จ)
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
            Serial.println("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: ระงับการชาร์จไฟ (หยุดชาร์จ) <<<");
            Serial.println(">>> ปลดตัวต้านทานจำลองสเตท C กลับเป็นสเตท B (VEHICLE_SIM_B -> HIGH, C -> LOW) <<<\n");
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            return;
        }
    }
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid argument\"}");
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=======================================================");
    Serial.println("🔌 เริ่มต้นระบบควบคุมและทดสอบสถานะ EVSE (A, B, C, E, Diode Fault)");
    Serial.println("=======================================================");

    // ตั้งค่าพินควบคุมวงจรจำลองรถ
    pinMode(VEHICLE_SIM_B_PIN, OUTPUT);
    pinMode(VEHICLE_SIM_C_PIN, OUTPUT);

    // เริ่มต้นในสถานะสแตนด์บาย (สเตท A - ปลดตัวต้านทานทั้งหมด)
    digitalWrite(VEHICLE_SIM_B_PIN, LOW);
    digitalWrite(VEHICLE_SIM_C_PIN, LOW);

    // ตั้งความละเอียด ADC เป็น 12 บิต (0-4095)
    analogReadResolution(12);

    // เริ่มส่งสัญญาณ PWM 1 kHz
    initPWM(CP_PWM_PIN);

    // ตั้งต้นให้เป็น State A (DC constant +12V -> 100% duty)
    setPWMDuty(CP_PWM_PIN, 1023);
    currentState = STATE_A;
    Serial.println(">>> บอร์ดเริ่มส่งสัญญาณ DC +12V (State A) รอเชื่อมต่อ <<<");

    // เชื่อมต่อระบบ Wi-Fi (ThPRUE / 12345678)
    Serial.println("\n📡 กำลังค้นหาและเชื่อมต่อ Wi-Fi SSID: ThPRUE...");
    WiFi.begin("ThPRUE", "12345678");

    // ตั้งค่ารอดับ 10 วินาทีเพื่อไม่ให้บอร์ดบูตค้างหากไม่มี Wi-Fi
    int wifiTimeout = 0;
    while (WiFi.status() != WL_CONNECTED && wifiTimeout < 20) {
        delay(500);
        Serial.print(".");
        wifiTimeout++;
    }

    if (WiFi.status() == WL_CONNECTED) {
        Serial.println("\n✅ เชื่อมต่อ Wi-Fi สำเร็จ!");
        Serial.print("🌐 ที่อยู่ IP สำหรับเข้าตั้งค่าผ่านเว็บแดชบอร์ด: http://");
        Serial.println(WiFi.localIP());
    } else {
        Serial.println("\n❌ ไม่สามารถเชื่อมต่อ Wi-Fi ได้ (ทำงานในโหมด Offline เคลื่อนที่อิสระ)");
    }

    // ตั้งค่าเส้นทาง Routing ของ Web Server
    server.on("/", handleRoot);
    server.on("/status", handleStatus);
    server.on("/set_limit", handleSetLimit);
    server.on("/set_charging", handleSetCharging);
    server.begin();
    Serial.println("💻 ระบบเว็บเซิร์ฟเวอร์ (Web Server) สแตนด์บายพร้อมทำงาน!");
}

void loop() {
    // 1. ตรวจสอบและประมวลผลคำขอจากเว็บเซิร์ฟเวอร์
    server.handleClient();

    // 2. อ่านข้อมูลจากโมดูล PZEM-004T ทุกๆ 1.5 วินาที
    if (millis() - lastPZEMReadTime >= 1500) {
        lastPZEMReadTime = millis();
        float v = pzem.voltage();
        float i = pzem.current();
        float p = pzem.power();
        float e = pzem.energy();
        float f = pzem.frequency();
        float pf = pzem.pf();

        // อัปเดตค่าเมื่ออ่านค่าสำเร็จ (ไม่เป็น NaN)
        if (!isnan(v)) pzemVoltage = v;
        if (!isnan(i)) pzemCurrent = i;
        if (!isnan(p)) pzemPower = p;
        if (!isnan(e)) pzemEnergy = e;
        if (!isnan(f)) pzemFrequency = f;
        if (!isnan(pf)) pzemPF = pf;
    }

    // 3. อ่านค่าแรงดันแบบรวดเร็วพิเศษ 200 ครั้ง
    int maxVal = 0;
    int minVal = 4095;
    for (int i = 0; i < 200; i++) {
        int val = analogRead(CP_ADC_PIN);
        if (val > maxVal) maxVal = val;
        if (val < minVal) minVal = val;
    }

    float minVolt = (minVal * 3.3) / 4095.0;
    float maxVolt = (maxVal * 3.3) / 4095.0;

    // บันทึกค่าลงตัวแปร Global
    minVoltGlobal = minVolt;
    maxVoltGlobal = maxVolt;

    // 4. วิเคราะห์หาสถานะจากแรงดันจริงที่ป้อนกลับเข้า MCU
    EVState currentCandidate = STATE_UNKNOWN;
    bool isPWMActive = false;
    if (currentState == STATE_B_NORMAL || currentState == STATE_C_NORMAL) {
        isPWMActive = isChargingAllowed;
    } else if (currentState == STATE_B_DIODE_FAULT || currentState == STATE_C_DIODE_FAULT || currentState == STATE_E_SHORT) {
        isPWMActive = true;
    }

    if (maxVolt > 3.1) {
        currentCandidate = STATE_A;
    } else if (maxVolt > 2.65) {
        if (isPWMActive && minVolt > 0.08) {
            currentCandidate = STATE_B_DIODE_FAULT;
        } else {
            currentCandidate = STATE_B_NORMAL;
        }
    } else if (maxVolt > 2.10) {
        if (isPWMActive && minVolt > 0.08) {
            currentCandidate = STATE_C_DIODE_FAULT;
        } else {
            currentCandidate = STATE_C_NORMAL;
        }
    } else {
        currentCandidate = STATE_E_SHORT;
    }

    // 5. Debounce filter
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

                // อัปเดตอุปกรณ์ทางกายภาพ (MOSFET ตัวต้านทาน B & C) และ PWM ตามสถานะใหม่
                switch (currentState) {
                    case STATE_A:
                        isChargingAllowed = false;
                        setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดสเตท B
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW); // ปลดสเตท C
                        Serial.println("[ACTION] PWM Disabled (+12V DC). Vehicle SIM both pins LOW (State A). Authorization reset.");
                        break;

                    case STATE_B_NORMAL:
                        if (isChargingAllowed) {
                            setPWMDuty(CP_PWM_PIN, currentDutyVal); // ปล่อยคลื่น PWM
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);   // สับตัวต้านทาน 2.7kΩ (State B)
                            digitalWrite(VEHICLE_SIM_C_PIN, HIGH);   // สับตัวต้านทาน 1.3kΩ เพื่อเริ่มชาร์จ (State C)
                            Serial.printf("[ACTION] PWM Enabled (1kHz, %.1f%% Duty). SIM both pins HIGH (State C requested).\n",
                                          (currentDutyVal * 100.0) / 1023.0);
                        } else {
                            setPWMDuty(CP_PWM_PIN, 1023); // แช่สัญญาณเป็น DC +12V
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);  // ต่อยึดสเตท B (2.7kΩ)
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);   // ปลดตัวต้านทานสเตท C
                            Serial.println("[ACTION] Vehicle Connected. PWM Suspended (+12V DC). SIM_B is HIGH, SIM_C is LOW (State B). Waiting for Start.");
                        }
                        break;

                    case STATE_C_NORMAL:
                        if (isChargingAllowed) {
                            setPWMDuty(CP_PWM_PIN, currentDutyVal);
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                            digitalWrite(VEHICLE_SIM_C_PIN, HIGH);
                            Serial.printf("[ACTION] Charging Active (%.1f%% Duty). SIM both pins HIGH (State C active). Charging started! ⚡\n",
                                          (currentDutyVal * 100.0) / 1023.0);
                        } else {
                            setPWMDuty(CP_PWM_PIN, 1023);
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH); // คืนสเตท B
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                            Serial.println("[ACTION] Charging Suspended. SIM_B is HIGH, SIM_C is LOW (State B).");
                        }
                        break;

                    case STATE_B_DIODE_FAULT:
                    case STATE_C_DIODE_FAULT:
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดสเตทเพื่อความปลอดภัย
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] DIODE FAULT DETECTED! SIM both pins LOW. PWM active for auto-recovery.");
                        break;

                    case STATE_E_SHORT:
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดสเตทเพื่อความปลอดภัย
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] SHORT TO GND DETECTED! SIM both pins LOW. PWM active for auto-recovery.");
                        break;

                    default:
                        break;
                }
            }
        }
    } else {
        lastCandidateState = currentCandidate;
        candidateCount = 1;
    }

    // 6. แสดงผลติดตามผ่าน Serial Monitor ทุกๆ 500ms
    if (millis() - lastPrintTime >= 500) {
        lastPrintTime = millis();
        const char* simEVState = "A (Disconnected)";
        if (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) {
            simEVState = digitalRead(VEHICLE_SIM_C_PIN) ? "C (Charging Request)" : "B (Connected)";
        }
        Serial.printf("[MONITOR] Min: %4d (%0.2fV) | Max: %4d (%0.2fV) | Diff: %0.2fV | State: %s | Limit: %0.1f A (Duty: %0.1f%%) | Sim EV: %s | PZEM: %.1fV, %.2fA, %.1fW, %.3fkWh\n",
                      minVal, minVolt, maxVal, maxVolt, (maxVolt - minVolt),
                      stateToString(currentState), currentAmps, (currentDutyVal * 100.0) / 1023.0,
                      simEVState, pzemVoltage, pzemCurrent, pzemPower, pzemEnergy);
    }

    delay(15);
}


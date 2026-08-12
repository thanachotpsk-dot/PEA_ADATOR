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
uint32_t currentDutyVal = 273;  // 26.6% ของ 1023
float currentAmps = 16.0;

// ตัวแปรเก็บค่าแรงดันเฉลี่ยของ ADC สำหรับ Web Server ดึงไปแสดงผล
float minVoltGlobal = 0.0;
float maxVoltGlobal = 0.0;

// อ็อบเจกต์ WebServer พอร์ต 80
WebServer server(80);

// ตัวแปรเก็บสถานะการอนุญาตชาร์จผ่านเว็บ (เริ่มต้นที่ true เพื่อรองรับ Plug & Charge เป็นปกติ)
bool isChargingAllowed = true;
bool hasChargeStarted = false;
bool isPZEMActive = false;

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
    <link href="https://fonts.googleapis.com/css2?family=Outfit:wght@300;400;500;600;700;800&display=swap" rel="stylesheet">
    <style>
        :root {
            --bg-color: #eef1f6;
            --card-bg: #ffffff;
            --border-color: #eef0f4;
            --text-main: #1f2937;
            --text-sub: #8a93a3;
            --green: #10b981;
            --green-dark: #059669;
            --green-light: #dcfce7;
            --blue: #2563eb;
            --blue-light: #dbeafe;
            --orange: #ea580c;
            --orange-light: #ffedd5;
            --purple: #7c3aed;
            --purple-light: #ede9fe;
            --teal: #0891b2;
            --teal-light: #cffafe;
            --pink: #db2777;
            --pink-light: #fce7f3;
            --yellow: #d97706;
            --yellow-light: #fef3c7;
            --red: #dc2626;
            --red-light: #fee2e2;
            --gray-light: #f1f3f7;
            --purple-pea: #70065C;
            --purple-pea-dark: #4d0140;
            --purple-pea-light: #f3e5f0;
        }
        * {
            box-sizing: border-box;
            margin: 0;
            padding: 0;
            font-family: 'Outfit', sans-serif;
            -webkit-tap-highlight-color: transparent;
        }
        body {
            background: var(--bg-color);
            color: var(--text-main);
            height: 100vh;
            overflow: hidden;
            display: flex;
            justify-content: center;
            padding: 12px 8px;
        }
        .page {
            width: 100%;
            max-width: 420px;
            display: flex;
            flex-direction: column;
            gap: 8px;
            overflow: hidden;
            height: 100%;
        }
        .card {
            background: var(--card-bg);
            border: 1px solid var(--border-color);
            border-radius: 24px;
            padding: 14px;
            box-shadow: 0 1px 2px rgba(16, 24, 40, 0.03), 0 10px 24px rgba(16, 24, 40, 0.05);
        }

        /* Header */
        .header-card {
            display: flex;
            align-items: flex-start;
            justify-content: space-between;
            gap: 8px;
        }
        .header-card h1 {
            font-size: 18px;
            font-weight: 800;
            letter-spacing: -0.3px;
            color: var(--text-main);
        }
        .header-card h1 .brand {
            color: var(--purple-pea);
        }
        .header-card p {
            margin-top: 2px;
            font-size: 10px;
            color: var(--text-sub);
        }
        .wifi-box {
            flex-shrink: 0;
            border: 1px solid var(--border-color);
            border-radius: 12px;
            padding: 8px 10px;
            display: flex;
            flex-direction: column;
            align-items: center;
            gap: 4px;
        }
        .wifi-box svg { color: var(--text-main); width: 16px; height: 16px; }
        .wifi-status {
            display: flex;
            align-items: center;
            gap: 3px;
            font-size: 8px;
            font-weight: 500;
            white-space: nowrap;
        }
        .dot {
            width: 7px;
            height: 7px;
            border-radius: 50%;
            background: var(--green);
            flex-shrink: 0;
            box-shadow: 0 0 0 3px rgba(16, 185, 129, 0.18);
        }
        .dot.dot-red { background: var(--red); box-shadow: 0 0 0 3px rgba(220, 38, 38, 0.18); }
        .dot.dot-yellow { background: var(--yellow); box-shadow: 0 0 0 3px rgba(217, 119, 6, 0.18); }
        .dot.dot-blue { background: var(--blue); box-shadow: 0 0 0 3px rgba(37, 99, 235, 0.18); }
        #wifi-text { color: var(--green-dark); }
        #wifi-text.disconnected { color: var(--red); }

        /* Status card */
        .status-card {
            display: flex;
            align-items: center;
            gap: 10px;
        }
        .status-icon-circle {
            width: 52px;
            height: 52px;
            border-radius: 50%;
            background: var(--green-light);
            display: flex;
            align-items: center;
            justify-content: center;
            flex-shrink: 0;
            transition: background 0.4s ease;
        }
        .status-icon-circle svg { color: var(--green-dark); width: 24px; height: 24px; transition: color 0.4s ease; }
        .status-icon-circle.icon-yellow { background: var(--yellow-light); }
        .status-icon-circle.icon-yellow svg { color: var(--yellow); }
        .status-icon-circle.icon-blue { background: var(--blue-light); }
        .status-icon-circle.icon-blue svg { color: var(--blue); }
        .status-icon-circle.icon-orange { background: var(--orange-light); }
        .status-icon-circle.icon-orange svg { color: var(--orange); }
        .status-icon-circle.icon-red { background: var(--red-light); }
        .status-icon-circle.icon-red svg { color: var(--red); }

        .status-info { flex-grow: 1; min-width: 0; }
        .status-title { font-size: 11px; color: var(--text-sub); margin-bottom: 2px; }
        .status-value { font-size: 14px; font-weight: 700; color: var(--text-main); line-height: 1.2; }
        .status-sub { margin-top: 3px; display: flex; align-items: center; gap: 4px; font-size: 10px; color: var(--green-dark); font-weight: 500; }
        .status-sub.sub-red { color: var(--red); }
        .status-sub.sub-orange { color: var(--orange); }

        .status-badges { display: flex; flex-direction: column; gap: 5px; align-items: stretch; flex-shrink: 0; }
        .pill {
            padding: 6px 12px;
            border-radius: 10px;
            font-size: 10px;
            font-weight: 600;
            text-align: center;
            white-space: nowrap;
            background: var(--gray-light);
            color: var(--text-sub);
        }
        .pill-power {
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 6px;
        }
        .pill-power svg { width: 14px; height: 14px; }
        .pill-green { background: var(--green-light); color: var(--green-dark); }
        .pill-yellow { background: var(--yellow-light); color: var(--yellow); }
        .pill-blue { background: var(--blue-light); color: var(--blue); }

        /* Section header */
        .section-header {
            display: flex;
            align-items: center;
            gap: 8px;
            font-size: 14px;
            font-weight: 700;
            color: var(--text-main);
            margin-bottom: 10px;
        }
        .icon-badge {
            width: 24px;
            height: 24px;
            border-radius: 8px;
            display: flex;
            align-items: center;
            justify-content: center;
            flex-shrink: 0;
        }
        .icon-badge svg { width: 13px; height: 13px; }
        .icon-badge-green { background: var(--green-light); color: var(--green-dark); }
        .icon-badge-main { background: var(--purple-pea-light); color: var(--purple-pea); }

        /* Metrics grid */
        .metrics-grid {
            display: grid;
            grid-template-columns: repeat(3, 1fr);
            gap: 6px;
        }
        .metric-tile {
            background: #ffffff;
            border-radius: 12px;
            padding: 10px 5px;
            display: flex;
            flex-direction: column;
            align-items: center;
            text-align: center;
            gap: 4px;
            border:1px solid #dcfce7;
        }
        .metric-tile .icon-badge { width: 28px; height: 28px; border-radius: 8px; }
        .metric-tile .icon-badge svg { width: 14px; height: 14px; }
        .metric-tile .icon-badge span { font-size: 12px; font-weight: 700; }
        .metric-label { font-size: 9px; color: var(--text-sub); }
        .metric-val { font-size: 12px; font-weight: 700; }
        .val-green { color: var(--green-dark); }
        .val-blue { color: var(--blue); }
        .val-orange { color: var(--orange); }
        .val-purple { color: var(--purple); }
        .val-teal { color: var(--teal); }
        .val-pink { color: var(--pink); }
        .bg-green { background: var(--green-light); color: var(--green-dark); }
        .bg-blue { background: var(--blue-light); color: var(--blue); }
        .bg-orange { background: var(--orange-light); color: var(--orange); }
        .bg-purple { background: var(--purple-light); color: var(--purple); }
        .bg-teal { background: var(--teal-light); color: var(--teal); }
        .bg-pink { background: var(--pink-light); color: var(--pink); }

        /* Slider / target */
        .slider-row {
            display: flex;
            align-items: center;
            gap: 8px;
            margin-bottom: 10px;
        }
        .slider-min, .slider-max {
            font-size: 10px;
            color: var(--text-sub);
            font-weight: 500;
            flex-shrink: 0;
        }
        input[type="range"] {
            flex-grow: 1;
            appearance: none;
            -webkit-appearance: none;
            height: 8px;
            border-radius: 5px;
            background: #e5e7eb;
            cursor: pointer;
            outline: none;
        }
        input[type="range"]::-webkit-slider-thumb {
            -webkit-appearance: none;
            width: 24px;
            height: 24px;
            border-radius: 50%;
            background: var(--purple-pea);
            border: 4px solid #ffffff;
            box-shadow: 0 2px 8px rgba(112, 6, 92, 0.5), 0 0 0 1px rgba(112,6,92,0.15);
            cursor: pointer;
        }
        input[type="range"]::-moz-range-thumb {
            width: 24px;
            height: 24px;
            border-radius: 50%;
            background: var(--purple-pea);
            border: 4px solid #ffffff;
            box-shadow: 0 2px 8px rgba(112, 6, 92, 0.5), 0 0 0 1px rgba(112,6,92,0.15);
            cursor: pointer;
        }
        input[type="range"]::-moz-range-track {
            height: 8px;
            border-radius: 5px;
            background: transparent;
        }

        .target-box {
            flex-shrink: 0;
            border: 1px solid var(--border-color);
            border-radius: 16px;
            padding: 10px 16px;
            text-align: center;
            position: relative;
        }
        .target-box .target-dot {
            position: absolute;
            top: 8px;
            right: 10px;
            width: 6px;
            height: 6px;
            border-radius: 50%;
            background: var(--purple-pea);
        }
        .target-value {
            display: flex;
            align-items: baseline;
            justify-content: center;
            gap: 3px;
            line-height: 1;
        }
        .target-value input {
            width: 40px;
            border: none;
            outline: none;
            background: transparent;
            font-size: 20px;
            font-weight: 800;
            color: var(--purple-pea);
            text-align: right;
            -moz-appearance: textfield;
            font-family: 'Outfit', sans-serif;
        }
        .target-value input::-webkit-outer-spin-button,
        .target-value input::-webkit-inner-spin-button {
            -webkit-appearance: none;
            margin: 0;
        }
        .target-value .unit {
            font-size: 14px;
            font-weight: 800;
            color: var(--purple-pea);
        }
        .target-label {
            font-size: 9px;
            color: var(--text-sub);
            margin-top: 1px;
        }

        .duty-bar {
            display: flex;
            align-items: center;
            gap: 8px;
            background: var(--purple-pea-light);
            border-radius: 12px;
            padding: 8px 12px;
            font-size: 10px;
            color: var(--purple-pea);
            font-weight: 500;
            margin-bottom: 8px;
        }
        .duty-bar svg { width: 14px; height: 14px; flex-shrink: 0; color: var(--purple-pea); }
        #duty-display { font-weight: 700; }

        .warning-box {
            display: flex;
            gap: 8px;
            background: #fff4ec;
            border: 1px solid #fde3cf;
            border-radius: 12px;
            padding: 10px 12px;
        }
        .warning-box svg { width: 16px; height: 16px; color: var(--orange); flex-shrink: 0; margin-top: 1px; }
        .warning-title { font-size: 10px; font-weight: 700; color: var(--orange); }
        .warning-sub { font-size: 9px; color: #a16a3f; margin-top: 2px; line-height: 1.3; }

        footer {
            text-align: center;
            font-size: 8px;
            color: var(--text-sub);
            padding: 2px 0 1px;
        }
    </style>
</head>
<body>
    <div class="page">

        <div class="card header-card">
            <div>
                <h1><span class="brand">PEA</span> ADAPTOR</h1>
                <p>ระบบควบคุมเครื่องชาร์จรถไฟฟ้าอัจฉริยะ (Wi-Fi Mode)</p>
            </div>
            <div class="wifi-box">
                <svg width="22" height="22" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round">
                    <path d="M5 12.55a11 11 0 0 1 14.08 0"/>
                    <path d="M1.42 9a16 16 0 0 1 21.16 0"/>
                    <path d="M8.53 16.11a6 6 0 0 1 6.95 0"/>
                    <line x1="12" y1="20" x2="12.01" y2="20"/>
                </svg>
                <div class="wifi-status"><span class="dot" id="wifi-dot"></span><span id="wifi-text">เชื่อมต่อ</span></div>
            </div>
        </div>

        <div class="card status-card">
            <div id="orb" class="status-icon-circle">
                <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">
                    <path d="M3 17V10.5l2.4-5A2 2 0 0 1 7.2 4.3h9.6a2 2 0 0 1 1.8 1.2l2.4 5V17"/>
                    <path d="M3 17a1.2 1.2 0 0 0 1.2 1.2h1.1A1.2 1.2 0 0 0 6.5 17"/>
                    <path d="M17.5 17a1.2 1.2 0 0 0 1.2 1.2h1.1A1.2 1.2 0 0 0 21 17"/>
                    <path d="M3 13.5h18"/>
                    <circle cx="6.5" cy="15.3" r="1.15" fill="currentColor" stroke="none"/>
                    <circle cx="17.5" cy="15.3" r="1.15" fill="currentColor" stroke="none"/>
                    <path d="M12.3 7.2 9.9 11h2.6l-1.2 3.1 3.6-4.2h-2.6z" fill="currentColor" stroke="none"/>
                </svg>
            </div>
            <div class="status-info">
                <div class="status-title">สถานะระบบปัจจุบัน</div>
                <div id="state-text" class="status-value">กำลังตรวจสอบ...</div>
                <div id="status-sub" class="status-sub"><span class="dot"></span><span id="status-sub-text">ระบบทำงานปกติ</span></div>
            </div>
            <div class="status-badges">
                <div id="sim-ev-badge" class="pill">SIM CAR: A</div>
                <div id="relay-badge" class="pill pill-power">
                    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round">
                        <path d="M18.36 6.64a9 9 0 1 1-12.73 0"/>
                        <line x1="12" y1="2" x2="12" y2="12"/>
                    </svg>
                    OFF
                </div>
            </div>
        </div>

        <div class="card">
            <div class="section-header">
                <span class="icon-badge icon-badge-main">
                    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round">
                        <polyline points="22 12 18 12 15 21 9 3 6 12 2 12"/>
                    </svg>
                </span>
                ข้อมูลพลังงานไฟฟ้า (PZEM-004T)
            </div>
            <div class="metrics-grid">
                <div class="metric-tile">
                    <span class="icon-badge bg-green">
                        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M13 2 3 14h9l-1 8 10-12h-9l1-8z"/></svg>
                    </span>
                    <div class="metric-label">แรงดันไฟฟ้า</div>
                    <div id="pzem-v" class="metric-val val-green">0.0 V</div>
                </div>
                <div class="metric-tile">
                    <span class="icon-badge bg-blue"><span>A</span></span>
                    <div class="metric-label">กระแสใช้งาน</div>
                    <div id="pzem-i" class="metric-val val-blue">0.00 A</div>
                </div>
                <div class="metric-tile">
                    <span class="icon-badge bg-orange">
                        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><polyline points="22 12 18 12 15 21 9 3 6 12 2 12"/></svg>
                    </span>
                    <div class="metric-label">กำลังไฟฟ้า</div>
                    <div id="pzem-p" class="metric-val val-orange">0.0 W</div>
                </div>
                <div class="metric-tile">
                    <span class="icon-badge bg-purple">
                        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="7" width="18" height="11" rx="2"/><line x1="22" y1="11" x2="22" y2="14"/><path d="M9 10.5 7 13h2.5L8 16" fill="currentColor" stroke="none"/></svg>
                    </span>
                    <div class="metric-label">หน่วยไฟสะสม</div>
                    <div id="pzem-e" class="metric-val val-purple">0.000 kWh</div>
                </div>
                <div class="metric-tile">
                    <span class="icon-badge bg-teal">
                        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M2 12c1.4-4.5 3-4.5 4.5 0s3.1 4.5 4.5 0 3.1-4.5 4.5 0 3.1 4.5 4.5 0"/></svg>
                    </span>
                    <div class="metric-label">ความถี่ไฟฟ้า</div>
                    <div id="pzem-f" class="metric-val val-teal">0.0 Hz</div>
                </div>
                <div class="metric-tile">
                    <span class="icon-badge bg-pink">
                        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><line x1="18" y1="20" x2="18" y2="10"/><line x1="12" y1="20" x2="12" y2="4"/><line x1="6" y1="20" x2="6" y2="14"/></svg>
                    </span>
                    <div class="metric-label">เพาเวอร์แฟคเตอร์</div>
                    <div id="pzem-pf" class="metric-val val-pink">0.00</div>
                </div>
            </div>
        </div>

        <div class="card">
            <div class="section-header">
                <span class="icon-badge icon-badge-main">
                    <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="5.2"/><circle cx="12" cy="12" r="1.4" fill="currentColor" stroke="none"/></svg>
                </span>
                ปรับระดับกระแสชาร์จ (Target Current)
            </div>

            <div class="slider-row">
                <span class="slider-min">6 A</span>
                <input type="range" id="amp-slider" min="6" max="40" step="1" value="16" oninput="syncLimitFromSlider(this.value)" onchange="sendLimit(this.value)">
                <span class="slider-max">40 A</span>
            </div>

            <div class="target-box" style="margin: 0 auto 8px; width: fit-content;">
                <span class="target-dot"></span>
                <div class="target-value">
                    <input type="number" id="amp-input" min="6" max="40" step="1" value="16" oninput="syncLimitFromInput(this.value)" onchange="sendLimit(this.value)">
                    <span class="unit">A</span>
                </div>
                <div class="target-label">Target</div>
            </div>

            <div class="duty-bar">
                <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 20a8 8 0 1 1 8-8"/><line x1="12" y1="12" x2="16" y2="8"/><circle cx="12" cy="12" r="1.2" fill="currentColor" stroke="none"/></svg>
                <span>สัดส่วนคลื่นสัญญาณ: <span id="duty-display">26.6% Duty Cycle</span></span>
            </div>

            <div class="warning-box">
                <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M10.29 3.86 1.82 18a2 2 0 0 0 1.71 3h16.94a2 2 0 0 0 1.71-3L13.71 3.86a2 2 0 0 0-3.42 0z"/><line x1="12" y1="9" x2="12" y2="13"/><line x1="12" y1="17" x2="12.01" y2="17"/></svg>
                <div>
                    <div class="warning-title">กระแสเริ่มต้น: พิกัดกระแสต่ำสุดสากลคือ 6.0 A</div>
                    <div class="warning-sub">ปรับต่ำกว่านี้ระบบชาร์จจะไม่ปล่อยสัญญาณชาร์จเพื่อความปลอดภัยครับ</div>
                </div>
            </div>
        </div>

        <footer>PEA ADAPTOR Control &middot; Wi-Fi Mode</footer>
    </div>

    <script>
        function updateSliderFill(val) {
            let min = 6, max = 40;
            let pct = ((val - min) / (max - min)) * 100;
            let slider = document.getElementById('amp-slider');
            slider.style.background = 'linear-gradient(to right, #70065C ' + pct + '%, #e5e7eb ' + pct + '%)';
        }

        function updateStatus() {
            fetch('/status')
                .then(response => response.json())
                .then(data => {
                    document.getElementById('wifi-dot').className = 'dot';
                    let wifiText = document.getElementById('wifi-text');
                    wifiText.innerText = 'เชื่อมต่อ';
                    wifiText.classList.remove('disconnected');

                    document.getElementById('pzem-v').innerText = data.pzemV.toFixed(1) + ' V';
                    document.getElementById('pzem-i').innerText = data.pzemI.toFixed(2) + ' A';
                    document.getElementById('pzem-p').innerText = data.pzemW.toFixed(1) + ' W';
                    document.getElementById('pzem-e').innerText = data.pzemWh.toFixed(3) + ' kWh';
                    document.getElementById('pzem-f').innerText = data.pzemHz.toFixed(1) + ' Hz';
                    document.getElementById('pzem-pf').innerText = data.pzemPF.toFixed(2);

                    let stateName = data.state;
                    let thName = stateName;
                    let iconClass = '';
                    let subClass = '';
                    let subText = 'ระบบทำงานปกติ';

                    if (stateName.includes("STATE A")) {
                        thName = "STATE A (สแตนด์บาย - รอเชื่อมต่อ)";
                    } else if (stateName.includes("STATE B") && stateName.includes("DIODE")) {
                        thName = "STATE B [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
                        iconClass = "icon-orange";
                        subClass = "sub-orange";
                        subText = "ตรวจพบความผิดปกติ";
                    } else if (stateName.includes("STATE B")) {
                        thName = "STATE B (เสียบสายแล้ว - รอสั่งชาร์จ)";
                        iconClass = "icon-yellow";
                        subClass = "";
                        subText = "รอสั่งชาร์จ";
                    } else if (stateName.includes("STATE C") && stateName.includes("DIODE")) {
                        thName = "STATE C [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
                        iconClass = "icon-orange";
                        subClass = "sub-orange";
                        subText = "ตรวจพบความผิดปกติ";
                    } else if (stateName.includes("STATE C")) {
                        thName = "STATE C (กำลังชาร์จไฟ - จ่ายพลังงาน) ⚡";
                        iconClass = "icon-blue";
                        subClass = "";
                        subText = "กำลังชาร์จไฟอยู่";
                    } else if (stateName.includes("STATE E")) {
                        thName = "STATE E [สายช็อตลงดิน / ลัดวงจร!] ❌";
                        iconClass = "icon-red";
                        subClass = "sub-red";
                        subText = "อันตราย - หยุดทำงาน";
                    }

                    document.getElementById('state-text').innerText = thName;

                    let orb = document.getElementById('orb');
                    orb.className = 'status-icon-circle ' + iconClass;

                    let statusSub = document.getElementById('status-sub');
                    statusSub.className = 'status-sub ' + subClass;
                    document.getElementById('status-sub-text').innerText = subText;

                    let relayBadge = document.getElementById('relay-badge');
                    if (data.relay) {
                        relayBadge.innerHTML = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M18.36 6.64a9 9 0 1 1-12.73 0"/><line x1="12" y1="2" x2="12" y2="12"/></svg> ON';
                        relayBadge.className = 'pill pill-power pill-green';
                    } else {
                        relayBadge.innerHTML = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"><path d="M18.36 6.64a9 9 0 1 1-12.73 0"/><line x1="12" y1="2" x2="12" y2="12"/></svg> OFF';
                        relayBadge.className = 'pill pill-power';
                    }

                    let simEvBadge = document.getElementById('sim-ev-badge');
                    if (simEvBadge && data.simEV) {
                        simEvBadge.innerText = 'SIM CAR: ' + data.simEV;
                        if (data.simEV === 'A') {
                            simEvBadge.className = 'pill';
                        } else if (data.simEV === 'B') {
                            simEvBadge.className = 'pill pill-yellow';
                        } else if (data.simEV === 'C') {
                            simEvBadge.className = 'pill pill-blue';
                        }
                    }

                    let activeAmp = Math.round(data.limitAmps);
                    if (document.activeElement !== document.getElementById('amp-slider') &&
                        document.activeElement !== document.getElementById('amp-input')) {
                        document.getElementById('amp-slider').value = activeAmp;
                        document.getElementById('amp-input').value = activeAmp;
                        updateDutyDisplay(activeAmp);
                        updateSliderFill(activeAmp);
                    }
                })
                .catch(err => {
                    console.error('Error fetching status:', err);
                    document.getElementById('wifi-dot').className = 'dot dot-red';
                    let wifiText = document.getElementById('wifi-text');
                    wifiText.innerText = 'ขาดการเชื่อมต่อ';
                    wifiText.classList.add('disconnected');
                });
        }

        function syncLimitFromSlider(val) {
            document.getElementById('amp-input').value = val;
            updateDutyDisplay(val);
            updateSliderFill(val);
        }

        function syncLimitFromInput(val) {
            let num = parseInt(val);
            if (num >= 6 && num <= 40) {
                document.getElementById('amp-slider').value = num;
                updateDutyDisplay(num);
                updateSliderFill(num);
            }
        }

        function updateDutyDisplay(amps) {
            let dutyPercent = amps / 0.6;
            document.getElementById('duty-display').innerText = dutyPercent.toFixed(1) + '% Duty Cycle';
        }

        function sendLimit(amps) {
            let num = parseInt(amps);
            if (num >= 6 && num <= 40) {
                fetch('/set_limit?amps=' + num)
                    .then(response => response.json())
                    .then(data => {
                        if (data.status === 'ok') {
                            updateStatus();
                        }
                    });
            }
        }

        updateSliderFill(document.getElementById('amp-slider').value);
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

// ฟังก์ชันปรับกระแสชาร์จสั่งงานผ่านหน้าเว็บ (รองรับปรับค่าละเอียด 6A - 40A)
void handleSetLimit() {
    if (server.hasArg("amps")) {
        float amps = server.arg("amps").toFloat();
        if (amps >= 6.0f && amps <= 40.0f) {
            currentAmps = amps;
            // สูตรมาตรฐาน SAE J1772: Duty Cycle (%) = Amps / 0.6
            // คำนวณเป็นค่าเอาท์พุตความละเอียด 10 บิต (0-1023): (Amps / 0.6) * 10.23 = Amps * 17.05
            currentDutyVal = (uint32_t)(amps * 17.05f + 0.5f);
            
            if (currentState != STATE_A) {
                setPWMDuty(CP_PWM_PIN, currentDutyVal);
            }
            Serial.printf("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: ปรับพิกัดกระแสชาร์จเป็น %.1f A (Duty: %d) <<<\n", currentAmps, currentDutyVal);
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            return;
        }
    }
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Invalid amps\"}");
}

// ฟังก์ชันสั่งปลดล็อคหัวชาร์จ / หยุดชาร์จชั่วคราวผ่านหน้าเว็บ
void handleSetCharging() {
    if (server.hasArg("allow")) {
        String allowVal = server.arg("allow");
        if (allowVal == "true") {
            isChargingAllowed = true;
            Serial.println("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: ทำงานปกติ (Resume) <<<");
        } else {
            isChargingAllowed = false;
            // บังคับหยุดชาร์จและสั่งให้รถปลดล็อคปืนทันที
            setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC (ไม่มีพัลส์ ➔ คลายล็อคปืนชาร์จ)
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH); // คืนสเตท B
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);  // ปลดสเตท C
            Serial.println("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: สั่งหยุดชาร์จชั่วคราว / ปลดล็อคปืน (Force Unlock) <<<");
        }
        server.send(200, "application/json", "{\"status\":\"ok\"}");
        return;
    }
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing allow argument\"}");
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
        if (!isnan(v)) {
            pzemVoltage = v;
            if (v > 50.0f) {
                isPZEMActive = true;
            }
        }
        if (!isnan(i)) pzemCurrent = i;
        if (!isnan(p)) pzemPower = p;
        if (!isnan(e)) pzemEnergy = e;
        if (!isnan(f)) pzemFrequency = f;
        if (!isnan(pf)) pzemPF = pf;

        // ระบบตรวจจับความปลอดภัยตัดไฟ (Auto Unlock):
        // ถ้าต่อ PZEM จริง และกำลังชาร์จอยู่ (hasChargeStarted) แต่ตอนนี้ไฟ AC ตกเหลือต่ำกว่า 50V (ตู้แรกตัดไฟ)
        if (isPZEMActive && hasChargeStarted && pzemVoltage < 50.0f) {
            isChargingAllowed = false;
            hasChargeStarted = false;
            setPWMDuty(CP_PWM_PIN, 1023); // หยุดปล่อยคลื่น PWM ทันที ➔ รถยนต์คลายล็อค
            digitalWrite(VEHICLE_SIM_B_PIN, HIGH); // สับสเตท B ไปหาตู้หลัก
            digitalWrite(VEHICLE_SIM_C_PIN, LOW);  // ปลดสเตท C
            Serial.println("\n>>> [AUTO UNLOCK] AC Power lost from primary EVSE. PWM suspended, simulated State B to allow gun release. <<<\n");
        }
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
    // สัญญาณ PWM ฝั่งส่งหารถ จะทำงานตลอดเวลายกเว้นสเตท A หรือเมื่อถูกสั่งหยุดชาร์จชั่วคราว
    bool isPWMActive = (currentState != STATE_A) && isChargingAllowed;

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

    // ตรวจจับการเริ่มชาร์จจริงเมื่อแรงดัน AC เข้ามาในขณะที่รถอยู่ในสเตท C (สำหรับใช้ตัดไฟ Auto-Unlock)
    if (currentState == STATE_C_NORMAL && isPZEMActive && pzemVoltage > 180.0f) {
        hasChargeStarted = true;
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

                // อัปเดตอุปกรณ์ทางกายภาพ (MOSFET ตัวต้านทาน B & C) และ PWM ตามสถานะใหม่ (State Mirroring)
                switch (currentState) {
                    case STATE_A:
                        isChargingAllowed = true; // รีเซ็ตกลับเป็นพร้อมทำงานอัตโนมัติเมื่อถอดสาย
                        hasChargeStarted = false;
                        setPWMDuty(CP_PWM_PIN, 1023); // จ่ายไฟตรง +12V DC
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดสเตท B
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW); // ปลดสเตท C
                        Serial.println("[ACTION] Vehicle Disconnected. Output CP set to +12V DC. faking State A to Charger 1. Resetting authorization.");
                        break;
                        
                    case STATE_B_NORMAL:
                        if (isChargingAllowed) {
                            setPWMDuty(CP_PWM_PIN, currentDutyVal); // ปล่อยคลื่น PWM หารถทันทีเพื่อตรวจเช็คกระแสชาร์จ
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);   // สับตัวต้านทาน 2.7kΩ ไปหาเครื่องแรก
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);    // ปลดตัวต้านทาน 1.3kΩ
                            Serial.printf("[ACTION] Vehicle Connected. Output PWM Enabled (1kHz, %.1f%% Duty). faking State B to Charger 1.\n", 
                                          (currentDutyVal * 100.0) / 1023.0);
                        } else {
                            setPWMDuty(CP_PWM_PIN, 1023); // สั่งแรงดันตรงนิ่งเพื่อหยุดชาร์จ/ปลดล็อค
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                            Serial.println("[ACTION] Vehicle Connected but Force Stopped. Output CP set to +12V DC.");
                        }
                        break;
                        
                    case STATE_C_NORMAL:
                        if (isChargingAllowed) {
                            setPWMDuty(CP_PWM_PIN, currentDutyVal); // ปล่อยคลื่น PWM ต่อเนื่อง
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);   // สับตัวต้านทาน 2.7kΩ ไปหาเครื่องแรก
                            digitalWrite(VEHICLE_SIM_C_PIN, HIGH);   // สับตัวต้านทาน 1.3kΩ เพื่อเริ่มดึงไฟชาร์จจากเครื่องแรก
                            Serial.printf("[ACTION] Vehicle Charging. Output PWM Active (%.1f%% Duty). faking State C to Charger 1. Charging active! ⚡\n", 
                                          (currentDutyVal * 100.0) / 1023.0);
                        } else {
                            setPWMDuty(CP_PWM_PIN, 1023); // หยุดสัญญาณ PWM ➔ แรงดันตรง 12V ➔ รถคลายล็อค
                            digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                            Serial.println("[ACTION] Vehicle request State C but Force Stopped. Output CP set to +12V DC (Unlock Gun).");
                        }
                        break;
                        
                    case STATE_B_DIODE_FAULT:
                    case STATE_C_DIODE_FAULT:
                        isChargingAllowed = false;
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดจำลองสเตทออกทั้งหมดเพื่อความปลอดภัย
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] DIODE FAULT DETECTED! faking State A/Error to Charger 1. PWM active for auto-recovery.");
                        break;
                        
                    case STATE_E_SHORT:
                        isChargingAllowed = false;
                        digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดจำลองสเตทออกทั้งหมดเพื่อความปลอดภัย
                        digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                        setPWMDuty(CP_PWM_PIN, currentDutyVal); // ยังคงจ่าย PWM เพื่อตรวจวัดขากลับ (Auto-recovery)
                        Serial.println("[SAFETY] SHORT TO GND DETECTED! faking State A/Error to Charger 1. PWM active for auto-recovery.");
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

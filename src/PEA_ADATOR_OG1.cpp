#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <PZEM004Tv30.h>

#define CP_PWM_PIN    4    // พินส่งสัญญาณ PWM (1 kHz) ไปวงจรขับ (+12V/-12V)
#define CP_ADC_PIN    39   // พินอ่านค่าแรงดัน CP (Input-Only) -- Removed to prevent short circuit
//#define CP_ADC_PIN    36   // ย้ายมาใช้พิน 36 (หรือ 34) แทนพิน 39 ที่ช็อต
#define CP_INPUT_ADC_PIN 34 // พินอ่านค่าแรงดัน CP ฝั่งตู้ชาร์จหลัก (Input CP)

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
float inputMinVoltGlobal = 0.0;
float inputMaxVoltGlobal = 0.0;

// อ็อบเจกต์ WebServer พอร์ต 80
WebServer server(80);

// ตัวแปรเก็บสถานะการอนุญาตชาร์จผ่านเว็บ (เริ่มต้นที่ true เพื่อรองรับ Plug & Charge เป็นปกติ)
bool isChargingAllowed = true;
bool hasChargeStarted = false;
bool isPZEMActive = false;
bool isManualSimMode = false;
bool state22 = false;
bool state19 = false;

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

// ฟังก์ชันระบุสถานะฝั่งตู้ชาร์จหลัก (Input CP) จากระดับแรงดันที่วัดได้
const char* getInputCPStateString(float minV, float maxV) {
    if (maxV > 2.80f) {
        return "STATE A (Disconnected)";
    } else if (maxV > 2.10f) {
        return "STATE B (Connected / Idle)";
    } else if (maxV > 1.40f) {
        if (minV < 0.5f) {
            return "STATE C (Charging - PWM Active) ⚡";
        } else {
            return "STATE C (Ready - DC Constant)";
        }
    } else {
        return "STATE E (Short/Error)";
    }
}

// โค้ดหน้าเว็บ Dashboard (HTML / CSS / JS) ออกแบบแนว Premium Dark Mode
const char html_page[] PROGMEM = R"rawliteral(
<!doctype html>
<html lang="th">
  <head>
    <meta charset="UTF-8" />
    <meta name="viewport" content="width=device-width, initial-scale=1.0" />
    <title>PEA Smart EVSE Control Dashboard</title>
    <link
      href="https://fonts.googleapis.com/css2?family=Prompt:wght@300;400;500;600;700;800&display=swap"
      rel="stylesheet"
    />
    <style>
      :root {
        --bg-color: #f6f8fc;

        --card-bg: #ffffff;

        --border-color: #e8edf5;

        --text-color: #1b2559;

        --text-secondary: #7e879b;

        --primary: #70065c;

        --primary-light: #f8eef6;

        --accent-green: #22c55e;
        --accent-yellow: #f59e0b;
        --accent-blue: #3b82f6;
        --accent-orange: #f97316;
        --accent-red: #ef4444;

        --shadow: 0 10px 35px rgba(15, 23, 42, 0.06);
      }
      * {
        box-sizing: border-box;
        margin: 0;
        padding: 0;
        font-family: "Prompt", sans-serif;
        -webkit-tap-highlight-color: transparent;
      }
      body {
        background: #ffffff;
        min-height: 100vh;
        display: flex;
        justify-content: center;
        align-items: center;
        padding: 24px;
      }

      .container {
        width: 100%;
        max-width: 480px;

        background: #fff;

        border: 1px solid #70065c15;

        border-radius: 28px;

        max-width: 500px;
        padding: 28px;

        box-shadow: 0 12px 30px rgba(174, 110, 226, 0.06);
      }
      .header {
        display: flex;

        justify-content: space-between;

        align-items: flex-start;

        margin-bottom: 18px;
      }

      .header h1 {
        font-size: 22px;

        font-weight: 800;

        color: #70065c;
      }

      .header p {
        margin-top: 4px;

        font-size: 12px;

        color: #8a94a6;
      }

      .wifi-status {
        display: flex;

        align-items: center;

        gap: 8px;

        background: #ecfdf3;

        color: #16a34a;

        border: 1px solid #bbf7d0;

        padding: 6px 12px;

        border-radius: 999px;

        font-size: 12px;

        font-weight: 600;
      }

      .wifi-dot {
        width: 8px;

        height: 8px;

        border-radius: 50%;

        background: #22c55e;

        box-shadow: 0 0 0 4px rgba(34, 197, 94, 0.15);
      }
      .status-card {
        background: #fff;

        border: 1px solid #eceff4;

        border-radius: 20px;

        padding: 18px;

        display: flex;

        align-items: center;

        gap: 16px;

        box-shadow: 0 6px 18px rgba(0, 0, 0, 0.04);
      }
      .status-icon {
        width: 52px;
        height: 52px;

        border-radius: 50%;

        display: flex;
        justify-content: center;
        align-items: center;

        background: #f4f7fc;

        flex-shrink: 0;
      }

      .status-dot {
        width: 18px;
        height: 18px;

        border-radius: 50%;

        background: #d1d5db;

        transition: 0.3s;
      }
      .state-A {
        background: #22c55e;

        box-shadow: 0 0 0 6px rgba(34, 197, 94, 0.15);
      }
      .state-B {
        background: #f59e0b;

        box-shadow: 0 0 0 6px rgba(245, 158, 11, 0.15);
      }
      .state-C {
        background: #3b82f6;

        box-shadow: 0 0 0 6px rgba(59, 130, 246, 0.15);
      }
      .state-O {
        background: radial-gradient(
          circle at 30% 30%,
          #fed7aa 0%,
          var(--accent-orange) 70%,
          #7c2d12 100%
        );
        box-shadow:
          inset 0 3px 6px rgba(255, 255, 255, 0.5),
          inset 0 -3px 6px rgba(0, 0, 0, 0.4),
          0 0 30px var(--accent-orange);
        animation: flash 1s infinite alternate;
      }
      .state-R {
        background: #ef4444;

        box-shadow: 0 0 0 6px rgba(239, 68, 68, 0.15);
      }

      @keyframes pulse {
        0% {
          transform: scale(0.95);
          opacity: 0.8;
        }
        50% {
          transform: scale(1.05);
          opacity: 1;
        }
        100% {
          transform: scale(0.95);
          opacity: 0.8;
        }
      }
      @keyframes flash {
        0% {
          opacity: 0.3;
          transform: scale(0.9);
        }
        100% {
          opacity: 1;
          transform: scale(1.05);
        }
      }
      @keyframes spin-glow {
        0% {
          transform: rotate(0deg) scale(0.98);
          filter: hue-rotate(0deg);
        }
        50% {
          transform: rotate(180deg) scale(1.05);
        }
        100% {
          transform: rotate(360deg) scale(0.98);
          filter: hue-rotate(360deg);
        }
      }
      .status-info {
        flex-grow: 1;
      }
      .status-title {
        font-size: 11px;

        color: #8c95aa;
      }
      .status-value {
        font-size: 17px;

        font-weight: 700;

        color: #1f2937;
      }
      .relay-badge {
        border-radius: 999px;

        padding: 6px 12px;

        font-size: 11px;

        font-weight: 700;
      }
      .relay-on {
        background: rgba(59, 130, 246, 0.15);
        color: #60a5fa;
        border: 1px solid rgba(59, 130, 246, 0.3);
      }
      .relay-off {
        background: rgba(255, 255, 255, 0.05);
        color: #9ca3af;
        border: 1px solid rgba(255, 255, 255, 0.1);
      }

      .metrics-grid {
        display: grid;
        grid-template-columns: repeat(3, 1fr);
        gap: 15px;
        margin-bottom: 25px;
      }
      .metric-box {
        border: 1px solid #e8edf5;
        border-radius: 16px;
      }
      .voltage .metric-label svg {
        color: #22c55e;
      }
      .current .metric-label svg {
        color: #3b82f680;
      }

      .power .metric-label svg {
        color: #f9731680;
      }

      .energy .metric-label svg {
        color: #7c3aed80;
      }

      .frequency .metric-label svg {
        color: #06b6d480;
      }

      .pf .metric-label svg {
        color: #ec489980;
      }
      .metric-box:hover {
        transform: translateY(-2px);

        box-shadow: 0 10px 18px rgba(0, 0, 0, 0.05);
      }
      .metric-box:hover {
        transform: translateY(-2px);

        box-shadow: 0 8px 20px rgba(15, 23, 42, 0.06);
      }
      .metric-label {
        display: flex;

        align-items: center;

        gap: 6px;
      }
      .metric-label svg {
        width: 14px;

        height: 14px;

        stroke-width: 2.2;

        color: #22c55e;
      }
      .unit {
        color: #9ca3af;

        font-size: 12px;

        font-weight: 400;
      }
      .metric-val {
        font-size: 22px;

        font-weight: 700;

        color: #1b2559;
      }
      .control-section {
        background: #ffffff;

        border: 1px solid var(--border-color);

        border-radius: 20px;

        padding: 20px;

        box-shadow: 0 6px 18px rgba(15, 23, 42, 0.04);
      }
      .section-title {
        color: #70065c;

        font-size: 14px;

        font-weight: 700;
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
      .btn.active-10A {
        border-color: var(--accent-red);
        box-shadow: 0 0 15px rgba(239, 68, 68, 0.4);
        background: rgba(239, 68, 68, 0.1);
        color: #fca5a5;
      }
      .btn.active-16A {
        border-color: var(--accent-yellow);
        box-shadow: 0 0 15px rgba(245, 158, 11, 0.4);
        background: rgba(245, 158, 11, 0.1);
        color: #fde047;
      }
      .btn.active-32A {
        border-color: var(--accent-green);
        box-shadow: 0 0 15px rgba(16, 185, 129, 0.4);
        background: rgba(16, 185, 129, 0.1);
        color: #6ee7b7;
      }
      .btn.active-40A {
        border-color: var(--accent-blue);
        box-shadow: 0 0 15px rgba(59, 130, 246, 0.4);
        background: rgba(59, 130, 246, 0.1);
        color: #93c5fd;
      }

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
        box-shadow: 0 0 15px rgba(239, 68, 68, 0.4);
        background: rgba(239, 68, 68, 0.15);
        color: #fca5a5;
      }

      footer {
        margin-top: 25px;
        text-align: center;
        font-size: 11px;
        color: #6b7280;
      }
      input[type="range"] {
        appearance: none;
        width: 100%;
        height: 6px;

        border-radius: 999px;

        background: #e5e7eb;

        outline: none;
      }

      input[type="range"]::-webkit-slider-thumb {
        appearance: none;

        width: 20px;
        height: 20px;

        border-radius: 50%;

        background: #70065c;

        border: 4px solid #fff;

        box-shadow: 0 4px 12px rgba(112, 6, 92, 0.35);

        cursor: pointer;
      }
    </style>
  </head>

  <body>
    <div
      class="container"
      style="padding: 15px; border-radius: 20px; max-width: 480px"
    >
      <header class="header">
        <div class="header-left">
          <h1>PEA ADAPTOR</h1>

          <p>ระบบควบคุมเครื่องชาร์จรถไฟฟ้าอัจฉริยะ (Wi-Fi Mode)</p>
        </div>

        <div class="wifi-status">
          <span class="wifi-dot"></span>
          <span id="wifi-text">Connected</span>
        </div>
      </header>

      <div
        class="status-card"
        style="
          padding: 12px;
          margin-bottom: 12px;
          gap: 12px;
          border-radius: 16px;
          align-items: center;
        "
      >
        <div class="status-icon">
          <div id="orb" class="status-dot"></div>
        </div>
        <div class="status-info">
          <div
            class="status-title"
            style="font-size: 11px; letter-spacing: 0.5px"
          >
            สถานะระบบปัจจุบัน
          </div>
          <div id="state-text" class="status-value" style="font-size: 14px">
            กำลังตรวจสอบ...
          </div>
        </div>
        <div
          style="
            display: flex;
            flex-direction: column;
            gap: 5px;
            align-items: flex-end;
            flex-shrink: 0;
          "
        >
          <div
            id="sim-ev-badge"
            class="relay-badge relay-off"
            style="
              padding: 4px 8px;
              font-size: 10px;
              white-space: nowrap;
              text-align: center;
              width: 78px;
              display: block;
              box-sizing: border-box;
            "
          >
            SIM CAR: A
          </div>
          <div
            id="relay-badge"
            class="relay-badge relay-off"
            style="
              padding: 4px 8px;
              font-size: 10px;
              white-space: nowrap;
              text-align: center;
              width: 78px;
              display: block;
              box-sizing: border-box;
            "
          >
            OFF
          </div>
        </div>
      </div>

      <!-- บล็อกแสดงสถานะฝั่งตู้ชาร์จหลัก (Input CP Status) -->
      <div
        style="
          background: #ffffff;
          border: 1px solid var(--border-color);
          border-radius: 16px;
          padding: 12px;
          margin-bottom: 12px;
          display: flex;
          justify-content: space-between;
          align-items: center;
          font-size: 11px;
        "
      >
        <div style="color: var(--text-secondary); font-weight: 500;">
          ตู้ชาร์จหลัก (Input CP):
        </div>
        <div style="text-align: right;">
          <span id="input-cp-state" style="font-weight: 700; color: var(--primary);">กำลังตรวจสอบ...</span>
          <br>
          <span id="input-cp-volts" style="font-size: 9.5px; color: var(--text-secondary);">0.00V - 0.00V</span>
        </div>
      </div>

      <!-- บล็อกควบคุมสเตทรถยนต์จำลอง (โหมดทดสอบแมนนวล / บายพาส) -->
      <div
        style="
          background: #ffffff;
          border: 1px solid var(--border-color);
          border-radius: 16px;
          padding: 12px;
          margin-bottom: 12px;
          text-align: left;
        "
      >
        <div style="display: flex; justify-content: space-between; align-items: center; font-size: 11px;">
          <span style="font-weight: 700; color: var(--primary);">CP Simulation Mode:</span>
          <select id="sim-mode-select" onchange="changeSimMode(this.value)" style="padding: 2px 6px; border-radius: 6px; border: 1px solid var(--border-color); font-size: 10px; outline: none; background: #fff; font-family: 'Prompt', sans-serif;">
            <option value="auto">Auto (Mirroring)</option>
            <option value="manual">Manual (Lab Test)</option>
          </select>
        </div>
        
        <div id="manual-controls-div" style="display: none; flex-direction: column; gap: 6px; border-top: 1px dashed var(--border-color); margin-top: 8px; padding-top: 8px;">
          <div style="display: flex; justify-content: space-between; align-items: center; font-size: 10.5px;">
            <span>GPIO 22 (R2700 / 2.7 kΩ):</span>
            <div>
              <button onclick="sendSimPin(22, 1)" id="btn-22-on" style="padding: 2px 8px; border-radius: 4px; border: none; font-size: 9px; font-weight: 600; cursor: pointer;">ON</button>
              <button onclick="sendSimPin(22, 0)" id="btn-22-off" style="padding: 2px 8px; border-radius: 4px; border: none; font-size: 9px; font-weight: 600; cursor: pointer; margin-left: 2px;">OFF</button>
            </div>
          </div>
          <div style="display: flex; justify-content: space-between; align-items: center; font-size: 10.5px;">
            <span>GPIO 19 (R1300 / 1.3 kΩ):</span>
            <div>
              <button onclick="sendSimPin(19, 1)" id="btn-19-on" style="padding: 2px 8px; border-radius: 4px; border: none; font-size: 9px; font-weight: 600; cursor: pointer;">ON</button>
              <button onclick="sendSimPin(19, 0)" id="btn-19-off" style="padding: 2px 8px; border-radius: 4px; border: none; font-size: 9px; font-weight: 600; cursor: pointer; margin-left: 2px;">OFF</button>
            </div>
          </div>
        </div>
      </div>

      <div
        class="section-title"
        style="font-size: 12px; margin-bottom: 6px; font-weight: 600"
      >
        ข้อมูลพลังงานไฟฟ้า (PZEM-004T)
      </div>
      <div
        class="metrics-grid"
        style="
          grid-template-columns: repeat(3, 1fr);
          gap: 6px;
          margin-bottom: 6px;
        "
      >
        <div
          class="metric-box voltage"
          style="padding: 12px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="zap"></i>
            Voltage
          </div>
          <div id="pzem-v" class="metric-val" style="font-size: 14px">
            0.0 <span class="unit">V</span>
          </div>
        </div>
        <div
          class="metric-box current"
          style="padding: 8px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="activity"></i>
            Current
          </div>
          <div id="pzem-i" class="metric-val" style="font-size: 14px">
            0.00 <span class="unit">A</span>
          </div>
        </div>
        <div
          class="metric-box power"
          style="padding: 8px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="trending-up"></i>
            Power
          </div>
          <div id="pzem-p" class="metric-val" style="font-size: 14px">
            0.0 <span class="unit">W</span>
          </div>
        </div>
      </div>
      <div
        class="metrics-grid"
        style="
          grid-template-columns: repeat(3, 1fr);
          gap: 6px;
          margin-bottom: 12px;
        "
      >
        <div
          class="metric-box energy"
          style="padding: 8px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="battery"></i>
            Energy
          </div>
          <div id="pzem-e" class="metric-val" style="font-size: 14px">
            0.000 <span class="unit">kWh</span>
          </div>
        </div>
        <div
          class="metric-box frequency"
          style="padding: 8px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="waves"></i>
            Frequency
          </div>
          <div id="pzem-f" class="metric-val" style="font-size: 14px">
            0.0 <span class="unit">Hz</span>
          </div>
        </div>
        <div
          class="metric-box pf"
          style="padding: 8px 4px; border-radius: 12px"
        >
          <div class="metric-label" style="font-size: 9px; margin-bottom: 2px">
            <i data-lucide="chart-column"></i>
            Power Factor
          </div>
          <div id="pzem-pf" class="metric-val" style="font-size: 14px">
            0.00
          </div>
        </div>
      </div>

      <!-- แท็บควบคุมและปรับระดับกระแสชาร์จ (Range Slider & Number Input) -->
      <div
        class="control-section"
        style="
          background: rgba(255, 255, 255, 0.02);
          border: 1px solid rgba(255, 255, 255, 0.05);
          border-radius: 16px;
          padding: 15px;
          margin-bottom: 10px;
        "
      >
        <div
          class="section-title"
          style="
            margin-bottom: 10px;
            font-weight: 500;
            font-size: 13px;
            background: #000;
            -webkit-background-clip: text;
            -webkit-text-fill-color: transparent;
            text-align: left;
          "
        >
          ปรับระดับกระแสชาร์จ (Target Current)
        </div>

        <div
          style="
            display: flex;
            align-items: center;
            justify-content: center;
            gap: 12px;
            margin-bottom: 12px;
          "
        >
          <input
            type="range"
            id="amp-slider"
            min="6"
            max="40"
            step="1"
            value="16"
            style="
              flex-grow: 1;
              accent-color: #3b82f6;
              height: 6px;
              border-radius: 3px;
              cursor: pointer;
            "
            oninput="syncLimitFromSlider(this.value)"
            onchange="sendLimit(this.value)"
          />
          <div
            style="
              display: flex;
              align-items: center;
              background: #f7f8fc;

              border: 1px solid #e7ebf2;
              border-radius: 14px;
              padding: 4px 8px;
            "
          >
            <input
              type="number"
              id="amp-input"
              min="6"
              max="40"
              step="1"
              value="16"
              style="
                width: 42px;
                background: transparent;
                border: none;
                color: #70065c;
                font-size: 16px;
                font-weight: 600;
                text-align: right;
                outline: none;
                -moz-appearance: textfield;
              "
              oninput="syncLimitFromInput(this.value)"
              onchange="sendLimit(this.value)"
            />
            <span
              style="
                color: #9ca3af;
                font-size: 12px;
                margin-left: 3px;
                font-weight: 600;
              "
              >A</span
            >
          </div>
        </div>

        <div
          style="
            font-size: 11px;
            color: #9ca3af;
            text-align: center;
            margin-bottom: 10px;
          "
        >
          สัดส่วนคลื่นสัญญาณ:
          <span id="duty-display" style="color: #60a5fa; font-weight: 600"
            >26.6% Duty Cycle</span
          >
        </div>

        <div
          style="
            background: rgba(239, 68, 68, 0.04);
            border: 1px solid rgba(239, 68, 68, 0.12);
            border-radius: 10px;
            padding: 8px 10px;
            font-size: 10.5px;
            color: #fca5a5;
            line-height: 1.4;
            text-align: left;
          "
        >
          ⚠️ <strong>กระแสขั้นต่ำ:</strong> พิกัดกระแสต่ำสุดสากลคือ
          <strong>6.0 A</strong>
          ปรับต่ำกว่านี้ระบบชาร์จจะไม่ปล่อยสัญญาณชาร์จเพื่อความปลอดภัยครับ
        </div>
      </div>
    </div>

    <script>
      function changeSimMode(mode) {
        let isManual = (mode === "manual");
        fetch("/set_sim_mode?manual=" + isManual)
          .then(res => res.json())
          .then(data => {
            document.getElementById("manual-controls-div").style.display = isManual ? "flex" : "none";
          });
      }
      function sendSimPin(pin, state) {
        fetch("/set_sim_pin?pin=" + pin + "&state=" + state)
          .then(res => res.json())
          .then(data => {
            updateStatus();
          });
      }
      function updateSliderFill(value) {
        const slider = document.getElementById("amp-slider");

        const min = slider.min;
        const max = slider.max;

        const percent = ((value - min) / (max - min)) * 100;

        slider.style.background = `linear-gradient(
            to right,
            #70065C 0%,
            #70065C ${percent}%,
            #E5E7EB ${percent}%,
            #E5E7EB 100%
        )`;
      }
      function updateStatus() {
        fetch("/status")
          .then((response) => response.json())
          .then((data) => {
            // อัปเดตข้อมูล PZEM-004T
            document.getElementById("pzem-v").innerText =
              data.pzemV.toFixed(1) + " V";
            document.getElementById("pzem-i").innerText =
              data.pzemI.toFixed(2) + " A";
            document.getElementById("pzem-p").innerText =
              data.pzemW.toFixed(1) + " W";
            document.getElementById("pzem-e").innerText =
              data.pzemWh.toFixed(3) + " kWh";
            document.getElementById("pzem-f").innerText =
              data.pzemHz.toFixed(1) + " Hz";
            document.getElementById("pzem-pf").innerText =
              data.pzemPF.toFixed(2);

            let stateName = data.state;
            let thName = stateName;
            let orbClass = "";

            if (stateName.includes("STATE A")) {
              thName = "STATE A (สแตนด์บาย - รอเชื่อมต่อ)";
              orbClass = "state-A";
            } else if (
              stateName.includes("STATE B") &&
              stateName.includes("DIODE")
            ) {
              thName = "STATE B [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
              orbClass = "state-O";
            } else if (stateName.includes("STATE B")) {
              thName = "STATE B (เสียบสายแล้ว - รอสั่งชาร์จ)";
              orbClass = "state-B";
            } else if (
              stateName.includes("STATE C") &&
              stateName.includes("DIODE")
            ) {
              thName = "STATE C [ตรวจพบน้ำเข้า / ไดโอดชำรุด!] ⚠️";
              orbClass = "state-O";
            } else if (stateName.includes("STATE C")) {
              thName = "STATE C (กำลังชาร์จไฟ - จ่ายพลังงาน) ⚡";
              orbClass = "state-C";
            } else if (stateName.includes("STATE E")) {
              thName = "STATE E [สายช็อตลงดิน / ลัดวงจร!] ❌";
              orbClass = "state-R";
            }

            document.getElementById("state-text").innerText = thName;

            let orb = document.getElementById("orb");
            orb.className = "status-glow " + orbClass;

            let relayBadge = document.getElementById("relay-badge");
            if (data.relay) {
              relayBadge.innerText = "ON";
              relayBadge.className = "relay-badge relay-on";
            } else {
              relayBadge.innerText = "OFF";
              relayBadge.className = "relay-badge relay-off";
            }

            let simEvBadge = document.getElementById("sim-ev-badge");
            if (simEvBadge && data.simEV) {
              simEvBadge.innerText = "SIM CAR: " + data.simEV;
              if (data.simEV === "A") {
                simEvBadge.className = "relay-badge relay-off";
                simEvBadge.style.background = "rgba(255, 255, 255, 0.05)";
                simEvBadge.style.color = "#9ca3af";
                simEvBadge.style.border = "1px solid rgba(255, 255, 255, 0.1)";
              } else if (data.simEV === "B") {
                simEvBadge.className = "relay-badge";
                simEvBadge.style.background = "rgba(245, 158, 11, 0.15)";
                simEvBadge.style.color = "#fbbf24";
                simEvBadge.style.border = "1px solid rgba(245, 158, 11, 0.3)";
              } else if (data.simEV === "C") {
                simEvBadge.className = "relay-badge";
                simEvBadge.style.background = "rgba(59, 130, 246, 0.15)";
                simEvBadge.style.color = "#60a5fa";
                simEvBadge.style.border = "1px solid rgba(59, 130, 246, 0.3)";
              }
            }

            // อัปเดตข้อมูล Input CP
            let stateStr = "STATE A (Disconnected)";
            let color = "#9ca3af";
            if (data.state22 && !data.state19) {
              stateStr = "STATE B (Connected / Idle)";
              color = "#fbbf24";
            } else if (data.state22 && data.state19) {
              stateStr = "STATE C (Charging) ⚡";
              color = "#3b82f6";
            } else if (!data.state22 && data.state19) {
              stateStr = "STATE E (Error) ❌";
              color = "#ef4444";
            } else {
              stateStr = "STATE A (Disconnected)";
              color = "#9ca3af";
            }
            
            let stateElem = document.getElementById("input-cp-state");
            if (stateElem) {
              stateElem.innerText = stateStr;
              stateElem.style.color = color;
            }
            
            if (data.inputMinVolt !== undefined && data.inputMaxVolt !== undefined) {
              document.getElementById("input-cp-volts").innerText = data.inputMinVolt.toFixed(2) + "V - " + data.inputMaxVolt.toFixed(2) + "V";
            }

            let activeAmp = Math.round(data.limitAmps);
            // อัปเดตสไลเดอร์และช่องป้อนค่าเฉพาะเมื่อผู้ใช้ไม่ได้กำลังโฟกัสควบคุมอยู่
            if (
              document.activeElement !==
                document.getElementById("amp-slider") &&
              document.activeElement !== document.getElementById("amp-input")
            ) {
              document.getElementById("amp-slider").value = activeAmp;
              document.getElementById("amp-input").value = activeAmp;
              updateDutyDisplay(activeAmp);
            }

            // ซิงโครไนซ์ค่าโหมดและสถานะปุ่มแมนนวลบน UI
            let modeSelect = document.getElementById("sim-mode-select");
            if (modeSelect) {
              modeSelect.value = data.manualMode ? "manual" : "auto";
              document.getElementById("manual-controls-div").style.display = data.manualMode ? "flex" : "none";
            }
            let btn22on = document.getElementById("btn-22-on");
            let btn22off = document.getElementById("btn-22-off");
            if (btn22on && btn22off) {
              if (data.state22) {
                btn22on.style.background = "#22c55e"; btn22on.style.color = "#fff";
                btn22off.style.background = "#e2e8f0"; btn22off.style.color = "#475569";
              } else {
                btn22on.style.background = "#e2e8f0"; btn22on.style.color = "#475569";
                btn22off.style.background = "#ef4444"; btn22off.style.color = "#fff";
              }
            }
            let btn19on = document.getElementById("btn-19-on");
            let btn19off = document.getElementById("btn-19-off");
            if (btn19on && btn19off) {
              if (data.state19) {
                btn19on.style.background = "#22c55e"; btn19on.style.color = "#fff";
                btn19off.style.background = "#e2e8f0"; btn19off.style.color = "#475569";
              } else {
                btn19on.style.background = "#e2e8f0"; btn19on.style.color = "#475569";
                btn19off.style.background = "#ef4444"; btn19off.style.color = "#fff";
              }
            }
          })
          .catch((err) => console.error("Error fetching status:", err));
      }

      function syncLimitFromSlider(val) {
        document.getElementById("amp-input").value = val;

        updateDutyDisplay(val);

        updateSliderFill(val);
      }
      updateSliderFill(document.getElementById("amp-slider").value);
      function syncLimitFromInput(val) {
        let num = parseInt(val);
        if (num >= 6 && num <= 40) {
          document.getElementById("amp-slider").value = num;
          updateDutyDisplay(num);
        }
      }

      function updateDutyDisplay(amps) {
        let dutyPercent = amps / 0.6;
        document.getElementById("duty-display").innerText =
          dutyPercent.toFixed(1) + "% Duty Cycle";
      }

      function sendLimit(amps) {
        let num = parseInt(amps);
        if (num >= 6 && num <= 40) {
          fetch("/set_limit?amps=" + num)
            .then((response) => response.json())
            .then((data) => {
              if (data.status === "ok") {
                updateStatus();
              }
            });
        }
      }

      setInterval(updateStatus, 1000);
      updateStatus();
    </script>
    <script src="https://unpkg.com/lucide@latest"></script>
    <script>
      lucide.createIcons();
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
    char json[550];
    const char* simEVState = "A";
    if (currentState != STATE_A) {
        simEVState = (digitalRead(VEHICLE_SIM_C_PIN) == HIGH) ? "C" : "B";
    }
    bool virtualRelay = isChargingAllowed && (currentState == STATE_C_NORMAL);
    snprintf(json, sizeof(json),
        "{\"state\":\"%s\",\"minVolt\":%.2f,\"maxVolt\":%.2f,\"diffVolt\":%.2f,\"inputMinVolt\":%.2f,\"inputMaxVolt\":%.2f,\"limitAmps\":%.1f,\"dutyPercent\":%.1f,\"relay\":%s,\"allow\":%s,\"simEV\":\"%s\",\"pzemV\":%.1f,\"pzemI\":%.2f,\"pzemW\":%.1f,\"pzemWh\":%.3f,\"pzemHz\":%.1f,\"pzemPF\":%.2f,\"manualMode\":%s,\"state22\":%s,\"state19\":%s}",
        stateToString(currentState),
        minVoltGlobal, maxVoltGlobal, (maxVoltGlobal - minVoltGlobal),
        inputMinVoltGlobal, inputMaxVoltGlobal,
        currentAmps, (currentDutyVal * 100.0) / 1023.0,
        virtualRelay ? "true" : "false",
        isChargingAllowed ? "true" : "false",
        simEVState,
        pzemVoltage, pzemCurrent, pzemPower, pzemEnergy, pzemFrequency, pzemPF,
        isManualSimMode ? "true" : "false",
        (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) ? "true" : "false",
        (digitalRead(VEHICLE_SIM_C_PIN) == HIGH) ? "true" : "false"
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
            if (!isManualSimMode) {
                digitalWrite(VEHICLE_SIM_B_PIN, HIGH); // คืนสเตท B
                digitalWrite(VEHICLE_SIM_C_PIN, LOW);  // ปลดสเตท C
            }
            Serial.println("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: สั่งหยุดชาร์จชั่วคราว / ปลดล็อคปืน (Force Unlock) <<<");
        }
        server.send(200, "application/json", "{\"status\":\"ok\"}");
        return;
    }
    server.send(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing allow argument\"}");
}

// ฟังก์ชันสลับโหมดจำลอง (Auto / Manual)
void handleSetSimMode() {
    if (server.hasArg("manual")) {
        isManualSimMode = (server.arg("manual") == "true");
        Serial.printf("\n>>> 🌐 สั่งงานผ่านหน้าเว็บ: เปลี่ยนโหมดควบคุมเป็น %s <<<\n", isManualSimMode ? "MANUAL" : "AUTO");
        if (isManualSimMode) {
            // สั่งพินทันทีตามสถานะแมนนวลล่าสุด
            digitalWrite(VEHICLE_SIM_B_PIN, state22 ? HIGH : LOW);
            digitalWrite(VEHICLE_SIM_C_PIN, state19 ? HIGH : LOW);
        }
        server.send(200, "application/json", "{\"status\":\"ok\"}");
        return;
    }
    server.send(400, "text/plain", "Bad Request");
}

// ฟังก์ชันปรับสถานะขาสัญญาณแมนนวล (เมื่อเปิดโหมด Manual)
void handleSetSimPin() {
    if (isManualSimMode) {
        if (server.hasArg("pin") && server.hasArg("state")) {
            int pin = server.arg("pin").toInt();
            int val = server.arg("state").toInt();
            bool state = (val == 1);
            
            if (pin == 22) {
                state22 = state;
                digitalWrite(VEHICLE_SIM_B_PIN, state ? HIGH : LOW);
                Serial.printf(">>> [Manual Mode] ตั้งค่า GPIO 22 (2.7k) เป็น %s <<<\n", state ? "HIGH" : "LOW");
            } else if (pin == 19) {
                state19 = state;
                digitalWrite(VEHICLE_SIM_C_PIN, state ? HIGH : LOW);
                Serial.printf(">>> [Manual Mode] ตั้งค่า GPIO 19 (1.3k) เป็น %s <<<\n", state ? "HIGH" : "LOW");
            }
            server.send(200, "application/json", "{\"status\":\"ok\"}");
            return;
        }
        server.send(400, "text/plain", "Bad Request");
    } else {
        server.send(403, "text/plain", "Forbidden: Not in Manual Simulation Mode");
    }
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
    
    // ตั้งค่าพินอ่านแรงดันตู้ชาร์จหลักเป็นอินพุต
    pinMode(CP_INPUT_ADC_PIN, INPUT);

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
    server.on("/set_sim_mode", handleSetSimMode);
    server.on("/set_sim_pin", handleSetSimPin);
    server.begin();
    Serial.println("💻 ระบบเว็บเซิร์ฟเวอร์ (Web Server) สแตนด์บายพร้อมทำงาน!");
}

void loop() {
    // 0. ตรวจสอบอินพุตทาง Serial Monitor เพื่อปลดล็อคหัวชาร์จฉุกเฉิน (กด 'u' หรือ 's' เพื่อหยุดชาร์จและปลดล็อคปืน)
    if (Serial.available() > 0) {
        char ch = Serial.read();
        if (ch == 'u' || ch == 'U' || ch == 's' || ch == 'S') {
            isChargingAllowed = false;
            Serial.println("\n>>> 🔓 [SERIAL] สั่งหยุดชาร์จชั่วคราวและปลดล็อคปืนหัวชาร์จ (Force Unlock) <<<");
        } else if (ch == 'r' || ch == 'R') {
            isChargingAllowed = true;
            Serial.println("\n>>> 🔌 [SERIAL] สั่งเปิดทำงานปกติ (Resume Normal Operation) <<<");
        }
    }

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
            if (!isManualSimMode) {
                digitalWrite(VEHICLE_SIM_B_PIN, HIGH); // สับสเตท B ไปหาตู้หลัก
                digitalWrite(VEHICLE_SIM_C_PIN, LOW);  // ปลดสเตท C
            }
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

    // 3.5 อ่านค่าแรงดันฝั่ง Input CP (ตู้ชาร์จหลัก) แบบรวดเร็วพิเศษ 200 ครั้ง
    int inputMaxVal = 0;
    int inputMinVal = 4095;
    for (int i = 0; i < 200; i++) {
        int val = analogRead(CP_INPUT_ADC_PIN);
        if (val > inputMaxVal) inputMaxVal = val;
        if (val < inputMinVal) inputMinVal = val;
    }

    float inputMinVolt = (inputMinVal * 3.3) / 4095.0;
    float inputMaxVolt = (inputMaxVal * 3.3) / 4095.0;

    inputMinVoltGlobal = inputMinVolt;
    inputMaxVoltGlobal = inputMaxVolt;

    // 4. วิเคราะห์หาสถานะจากแรงดันจริงที่ป้อนกลับเข้า MCU
    EVState currentCandidate = STATE_UNKNOWN;
    
    // ตรวจสอบว่าตู้ชาร์จหลักเริ่มจ่ายสัญญาณ PWM (เปิดการชาร์จจากแอปเครื่องแรก) แล้วหรือยัง
    // อิงตาม Log STATE_CC: ยอดบวก 2.42V ยอดลบ/ขอบล่างตกไปที่ 0V (minVolt < 0.5V)
    bool primaryEVSEHasPWM = (inputMinVoltGlobal < 0.5f && inputMaxVoltGlobal > 2.0f);
    
    // สัญญาณ PWM ฝั่งส่งหารถ จะทำงานเมื่อรถเชื่อมต่ออยู่ (ไม่ใช่สเตท A) และได้รับสิทธิชาร์จ และตู้หลักต้องจ่าย PWM มาแล้ว
    bool isPWMActive = (currentState != STATE_A) && isChargingAllowed && primaryEVSEHasPWM;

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

                EVState previousState = debouncedState; // เก็บสถานะก่อนหน้าไว้ เพื่อตรวจว่าเพิ่งจบชาร์จ (C -> B) หรือไม่
                debouncedState = currentCandidate;
                currentState = currentCandidate;

                // อัปเดตอุปกรณ์ทางกายภาพ (MOSFET ตัวต้านทาน B & C) ตามสถานะใหม่ (State Mirroring)
                if (!isManualSimMode) {
                    switch (currentState) {
                        case STATE_A:
                            isChargingAllowed = true; // รีเซ็ตกลับเป็นพร้อมทำงานอัตโนมัติเมื่อถอดสาย
                            hasChargeStarted = false;
                            digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดสเตท B
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW); // ปลดสเตท C
                            Serial.println("[ACTION] Vehicle Disconnected. Output CP set to +12V DC. faking State A to Charger 1. Resetting authorization.");
                            break;
                            
                        case STATE_B_NORMAL:
                            if (previousState == STATE_C_NORMAL) {
                                // รถเพิ่งจบชาร์จเอง (เปลี่ยนจาก C -> B ตามธรรมชาติ เช่นแบตเต็ม)
                                // ต้องบังคับหยุด PWM ทันที ไม่งั้นรถจะไม่เห็นสัญญาณ "จบเซสชัน" และไม่ปลดล็อคเดือยหัวชาร์จ
                                isChargingAllowed = false; // ต้องถอดปลั๊กออก (State A) หรือกด Resume เพื่อเริ่มเซสชันใหม่
                                hasChargeStarted = false;
                                digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                                digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                                Serial.println("[ACTION] Vehicle finished charging naturally (C->B). Output CP forced to +12V DC to release connector lock.");
                            } else if (isChargingAllowed) {
                                digitalWrite(VEHICLE_SIM_B_PIN, HIGH);   // สับตัวต้านทาน 2.7kΩ ไปหาเครื่องแรก
                                digitalWrite(VEHICLE_SIM_C_PIN, LOW);    // ปลดตัวต้านทาน 1.3kΩ
                                Serial.printf("[ACTION] Vehicle Connected. Output CP initialized. faking State B to Charger 1.\n");
                            } else {
                                digitalWrite(VEHICLE_SIM_B_PIN, HIGH);
                                digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                                Serial.println("[ACTION] Vehicle Connected but Force Stopped. Output CP set to +12V DC.");
                            }
                            break;
                            
                        case STATE_C_NORMAL:
                            if (isChargingAllowed) {
                                digitalWrite(VEHICLE_SIM_B_PIN, HIGH);   // สับตัวต้านทาน 2.7kΩ ไปหาเครื่องแรก
                                digitalWrite(VEHICLE_SIM_C_PIN, HIGH);   // สับตัวต้านทาน 1.3kΩ เพื่อเริ่มดึงไฟชาร์จจากเครื่องแรก
                                Serial.printf("[ACTION] Vehicle Charging. faking State C to Charger 1. Charging active! ⚡\n");
                            } else {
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
                            Serial.println("[SAFETY] DIODE FAULT DETECTED! faking State A/Error to Charger 1. PWM active for auto-recovery.");
                            break;
                            
                        case STATE_E_SHORT:
                            isChargingAllowed = false;
                            digitalWrite(VEHICLE_SIM_B_PIN, LOW); // ปลดจำลองสเตทออกทั้งหมดเพื่อความปลอดภัย
                            digitalWrite(VEHICLE_SIM_C_PIN, LOW);
                            Serial.println("[SAFETY] SHORT TO GND DETECTED! faking State A/Error to Charger 1. PWM active for auto-recovery.");
                            break;
                            
                        default:
                            break;
                    }
                }
            }
        }
    } else {
        lastCandidateState = currentCandidate;
        candidateCount = 1;
    }

    // 5.5 ซิงโครไนซ์สถานะคลื่น PWM ฝั่งส่งหารถจริง (Output CP) ตามสเตทและเงื่อนไขการทำงานจริง
    uint32_t targetDuty = 1023; // ค่าเริ่มต้นเป็น DC +12V (State A)
    if (currentState == STATE_A) {
        targetDuty = 1023;
    } else if (currentState == STATE_B_NORMAL || currentState == STATE_C_NORMAL) {
        targetDuty = isPWMActive ? currentDutyVal : 1023;
    } else {
        // สำหรับเคส Diode Fault หรือ Short ให้คงการจ่าย PWM ไว้เพื่อตรวจสอบสัญญาณกลับมา (Auto-recovery)
        targetDuty = currentDutyVal;
    }

    static uint32_t lastTargetDuty = 9999;
    if (targetDuty != lastTargetDuty) {
        setPWMDuty(CP_PWM_PIN, targetDuty);
        lastTargetDuty = targetDuty;
    }

    // 6. แสดงผลติดตามผ่าน Serial Monitor ทุกๆ 500ms
    if (millis() - lastPrintTime >= 500) {
        lastPrintTime = millis();
        const char* simEVState = "A (Disconnected)";
        if (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) {
            simEVState = digitalRead(VEHICLE_SIM_C_PIN) ? "C (Charging Request)" : "B (Connected)";
        }
        
        // อ่านค่าสถานะทางกายภาพของ MOSFET Q1 และ Q2 ณ ปัจจุบัน
        const char* q2_state = (digitalRead(VEHICLE_SIM_B_PIN) == HIGH) ? "HIGH (ON)" : "LOW (OFF)";
        const char* q1_state = (digitalRead(VEHICLE_SIM_C_PIN) == HIGH) ? "HIGH (ON)" : "LOW (OFF)";
        
        Serial.printf("[MONITOR] Min: %4d (%0.2fV) | Max: %4d (%0.2fV) | Diff: %0.2fV | State: %s | Limit: %0.1f A (Duty: %0.1f%%) | Sim EV: %s | Q2(G22-R2700): %s, Q1(G19-R1300): %s | Input CP: %0.2fV-%0.2fV (%s) | PZEM: %.1fV, %.2fA, %.1fW, %.3fkWh\n",
                      minVal, minVolt, maxVal, maxVolt, (maxVolt - minVolt),
                      stateToString(currentState), currentAmps, (currentDutyVal * 100.0) / 1023.0,
                      simEVState, q2_state, q1_state, inputMinVoltGlobal, inputMaxVoltGlobal, 
                      getInputCPStateString(inputMinVoltGlobal, inputMaxVoltGlobal),
                      pzemVoltage, pzemCurrent, pzemPower, pzemEnergy);
    }

    delay(15);
}

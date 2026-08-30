// Dynamic API URLs based on current browser address
const apiBase = `${window.location.protocol}//${window.location.host}`;
const wsProtocol = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
const wsUrl = `${wsProtocol}//${window.location.host}/ws?role=frontend`;

let ws;
let selectedDeviceId = null;
let historyChart = null;
let lastKnownResidentLimit = null;
let lastKnownAdminLimit = null;

// Preset 10 devices for simulation
const TOTAL_SIMULATED_DEVICES = 10;
const devicesMap = new Map();

// Resident Mode variables
let isResidentMode = false;
let residentDeviceId = null;
let residentSessionStartEnergy = null;
let residentUserControlEnabled = true;
let lastResidentData = null;

// Check URL search parameters on start
const urlParams = new URLSearchParams(window.location.search);
if (urlParams.has('device_id')) {
  isResidentMode = true;
  residentDeviceId = urlParams.get('device_id');
}

// Initialize the 10 placeholders in the UI (Admin Mode)
function initializeDeviceGrid() {
  const container = document.getElementById('chargers-container');
  container.innerHTML = ''; // Clear spinner

  for (let i = 1; i <= TOTAL_SIMULATED_DEVICES; i++) {
    const id = `PEA-EVSE-${String(i).padStart(3, '0')}`;
    devicesMap.set(id, {
      device_id: id,
      device_name: `ตู้ชาร์จจำลอง #${i}`,
      status: 'OFFLINE',
      state: 'STATE_A',
      voltage: 0,
      current: 0,
      power: 0,
      energy_kwh: 0,
      user_control_enabled: true,
    });
    renderDeviceCard(id);
  }
}

// Generate/Update HTML card in the DOM (Admin Mode)
function renderDeviceCard(id) {
  const data = devicesMap.get(id);
  const container = document.getElementById('chargers-container');
  let card = document.getElementById(`card-${id}`);

  const isOnline = data.status === 'ONLINE';
  const statusTag = isOnline ? '<span class="online-tag">ONLINE</span>' : '<span class="offline-tag">OFFLINE</span>';
  const stateColorClass = isOnline ? data.state : 'OFFLINE';

  const innerHTML = `
    <div class="card-header">
      <div class="card-title">
        <h3>${data.device_name}</h3>
        <span>ID: ${data.device_id}</span>
      </div>
      ${statusTag}
    </div>
    <div class="metrics-grid">
      <div class="metric-item">
        <span class="metric-label">แรงดันไฟ (Voltage)</span>
        <span class="metric-value" id="voltage-${id}">${isOnline ? parseFloat(data.voltage).toFixed(1) : '0.0'} V</span>
      </div>
      <div class="metric-item">
        <span class="metric-label">กระแสไฟ (Current)</span>
        <span class="metric-value" id="current-${id}">${isOnline ? parseFloat(data.current).toFixed(2) : '0.00'} A</span>
      </div>
      <div class="metric-item">
        <span class="metric-label">กำลังไฟฟ้า (Power)</span>
        <span class="metric-value" id="power-${id}">${isOnline ? parseFloat(data.power).toFixed(3) : '0.000'} kW</span>
      </div>
      <div class="metric-item">
        <span class="metric-label">พลังงานสะสม (Energy)</span>
        <span class="metric-value" id="energy-${id}">${isOnline ? parseFloat(data.energy_kwh).toFixed(3) : '0.000'} kWh</span>
      </div>
    </div>
    <div class="card-footer">
      <div class="footer-indicator-row" style="display: flex; justify-content: space-between; align-items: center; width: 100%; margin-bottom: 8px;">
        <div class="state-indicator">
          <span class="state-dot ${stateColorClass}"></span>
          <span id="state-txt-${id}">${isOnline ? formatStateLabel(data.state) : 'รอการเชื่อมต่อ'}</span>
        </div>
        <div class="user-control-toggle" style="display: flex; align-items: center; gap: 6px; font-size: 0.85rem;" onclick="toggleUserControl(event, '${id}')">
          <span style="color: var(--text-secondary);">คุมหน้าตู้:</span>
          <span class="control-toggle-badge ${data.user_control_enabled ? 'enabled' : 'disabled'}" id="toggle-badge-${id}">
            ${data.user_control_enabled ? 'อนุมัติ' : 'ระงับ'}
          </span>
        </div>
      </div>
      <div class="footer-actions">
        <button class="control-btn" onclick="openControlModal(event, '${id}')" ${!isOnline ? 'disabled style="opacity: 0.5; cursor: not-allowed;"' : ''}>
          <i class="fa-solid fa-sliders"></i> สั่งการ
        </button>
        <button class="audit-btn" onclick="openAuditModal(event, '${id}')">
          <i class="fa-solid fa-clock-rotate-left"></i> ประวัติชาร์จ
        </button>
      </div>
    </div>
  `;

  if (!card) {
    card = document.createElement('div');
    card.id = `card-${id}`;
    card.className = 'charger-card';
    card.addEventListener('click', (event) => {
      if (isOnline) openControlModal(event, id);
    });
    container.appendChild(card);
  }

  card.innerHTML = innerHTML;
}

function formatStateLabel(state) {
  switch (state) {
    case 'STATE_A': return 'Standby (รอเชื่อมต่อ)';
    case 'STATE_B': return 'Connected (เสียบสายแล้ว)';
    case 'STATE_C': return 'Charging (กำลังชาร์จไฟ) ⚡';
    case 'STATE_E': return 'Error (กระแสลัดวงจร) ❌';
    default: return state || 'ไม่ระบุ';
  }
}

// Fetch list of known devices from DB and sync statuses
async function syncDevicesFromDatabase() {
  try {
    const res = await fetch(`${apiBase}/api/devices`);
    const dbDevices = await res.json();

    dbDevices.forEach(dev => {
      if (devicesMap.has(dev.device_id)) {
        const current = devicesMap.get(dev.device_id);
        current.status = dev.status;
        current.device_name = dev.device_name || current.device_name;
        current.user_control_enabled = dev.user_control_enabled;
        devicesMap.set(dev.device_id, current);
        renderDeviceCard(dev.device_id);
      }
    });

    updateSummaryCards();
  } catch (err) {
    console.error('Failed to sync devices from database:', err);
  }
}

// Toggle user control permission for a specific device (Admin Mode)
async function toggleUserControl(event, deviceId) {
  event.stopPropagation(); // Prevent opening control modal
  
  if (!devicesMap.has(deviceId)) return;
  const dev = devicesMap.get(deviceId);
  const nextState = !dev.user_control_enabled;

  try {
    const res = await fetch(`${apiBase}/api/devices/${deviceId}/user-control`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ userControlEnabled: nextState })
    });
    
    const result = await res.json();
    if (result.success) {
      dev.user_control_enabled = nextState;
      devicesMap.set(deviceId, dev);
      renderDeviceCard(deviceId);
    } else {
      alert(`ล้มเหลว: ${result.error || 'ไม่สามารถตั้งค่าสิทธิ์ควบคุมได้'}`);
    }
  } catch (err) {
    console.error('Failed to toggle user control:', err);
    alert('เกิดข้อผิดพลาดในการเปลี่ยนสิทธิ์ควบคุมปุ่มหน้าตู้');
  }
}

// Connect to real-time WebSocket server
function connectWebSocket() {
  console.log(`Connecting to WebSocket at: ${wsUrl}`);
  ws = new WebSocket(wsUrl);

  ws.onopen = () => {
    if (isResidentMode) {
      setResidentStatusChip(true);
      syncResidentDevice();
    } else {
      document.getElementById('ws-status-indicator').className = 'status-indicator online';
      document.getElementById('ws-status-text').innerText = 'เชื่อมต่อเรียลไทม์สำเร็จ';
      syncDevicesFromDatabase();
    }
  };

  ws.onmessage = (event) => {
    try {
      const data = JSON.parse(event.data);
      console.log('Received WebSocket message:', data);

      if (data.type === 'telemetry_broadcast') {
        const devId = data.device_id;
        const power = (data.voltage * data.current) / 1000.0; // kW

        if (isResidentMode) {
          if (devId === residentDeviceId) {
            // Determine if device is actively charging (STATE_C or started flag)
            const isCharging = data.state === 'STATE_C' || data.started;
            if (isCharging) {
              if (residentSessionStartEnergy === null) {
                residentSessionStartEnergy = parseFloat(data.energy_kwh || 0);
              }
            } else {
              residentSessionStartEnergy = null;
            }

            lastResidentData = {
              status: 'ONLINE',
              state: data.state,
              voltage: data.voltage,
              current: data.current,
              power: power,
              energy_kwh: data.energy_kwh,
              limit: data.limit,
              cp_in_max: data.cp_in_max
            };

            updateResidentUI(lastResidentData);

            if (historyChart) {
              updateChartData(data);
            }
          }
        } else {
          // Admin Mode
          if (devicesMap.has(devId)) {
            const current = devicesMap.get(devId);
            current.status = 'ONLINE';
            current.state = data.state;
            current.voltage = data.voltage;
            current.current = data.current;
            current.power = power;
            current.energy_kwh = data.energy_kwh;
            
            // Diagnostics
            current.cp_min = data.cp_min;
            current.cp_max = data.cp_max;
            current.cp_in_min = data.cp_in_min;
            current.cp_in_max = data.cp_in_max;
            current.duty = data.duty;
            current.limit = data.limit;
            current.allowed = data.allowed;
            current.started = data.started;
            
            devicesMap.set(devId, current);

            renderDeviceCard(devId);
            updateSummaryCards();

            if (selectedDeviceId === devId) {
              updateDiagnosticsUI(data);
              if (historyChart) {
                updateChartData(data);
              }
            }
          }
        }
      } else if (data.type === 'device_status') {
        const devId = data.device_id;
        const status = data.status;

        if (isResidentMode) {
          if (devId === residentDeviceId) {
            setResidentStatusChip(status === 'ONLINE');
            if (status === 'OFFLINE') {
              lastResidentData = {
                status: 'OFFLINE',
                state: 'STATE_A',
                voltage: 0,
                current: 0,
                power: 0,
                energy_kwh: 0
              };
              updateResidentUI(lastResidentData);
            }
          }
        } else {
          // Admin Mode
          if (devicesMap.has(devId)) {
            const current = devicesMap.get(devId);
            current.status = status;
            if (status === 'OFFLINE') {
              current.voltage = 0;
              current.current = 0;
              current.power = 0;
            }
            devicesMap.set(devId, current);
            renderDeviceCard(devId);
            updateSummaryCards();
          }
        }
      } else if (data.type === 'user_control_broadcast') {
        const devId = data.device_id;
        const enabled = data.user_control_enabled;

        if (isResidentMode) {
          if (devId === residentDeviceId) {
            residentUserControlEnabled = enabled;
            if (lastResidentData) {
              updateResidentUI(lastResidentData);
            } else {
              updateResidentUI({
                status: 'ONLINE',
                state: 'STATE_A',
                voltage: 0,
                current: 0,
                power: 0,
                energy_kwh: 0
              });
            }
          }
        } else {
          // Admin Mode
          if (devicesMap.has(devId)) {
            const current = devicesMap.get(devId);
            current.user_control_enabled = enabled;
            devicesMap.set(devId, current);
            renderDeviceCard(devId);
          }
        }
      }
    } catch (err) {
      console.error('Error handling WS message:', err);
    }
  };

  ws.onclose = () => {
    if (isResidentMode) {
      setResidentStatusChip(false);
    } else {
      document.getElementById('ws-status-indicator').className = 'status-indicator offline';
      document.getElementById('ws-status-text').innerText = 'การเชื่อมต่อหลุด - กำลังเชื่อมต่อใหม่...';
    }
    setTimeout(connectWebSocket, 5000);
  };
}

// Update Top stats summaries (Admin Mode)
function updateSummaryCards() {
  let onlineCount = 0;
  let totalPower = 0.0;

  devicesMap.forEach(dev => {
    if (dev.status === 'ONLINE') {
      onlineCount++;
      totalPower += parseFloat(dev.power || 0);
    }
  });

  document.getElementById('online-chargers-count').innerText = onlineCount;
  document.getElementById('total-power-consumption').innerText = totalPower.toFixed(3);
}

// Open Control Modal / Diagnostics Console (Admin Mode)
async function openControlModal(event, deviceId) {
  if (event) {
    event.stopPropagation(); // Avoid triggering card click bubble
  }
  selectedDeviceId = deviceId;
  lastKnownAdminLimit = null; // Reset limit sync logic
  document.getElementById('modal-device-id').innerText = deviceId;
  
  // Reset diagnostics UI text while loading
  resetDiagnosticsUI();
  
  const modal = document.getElementById('control-modal');
  modal.classList.remove('hidden');

  // Load history logs and draw the chart inside the modal
  await showDeviceHistory(deviceId, 'history-chart');

  // Sync current limit slider
  if (devicesMap.has(deviceId)) {
    const dev = devicesMap.get(deviceId);
    if (dev.status === 'ONLINE') {
      document.getElementById('amp-limit-range').value = dev.limit || 16;
      document.getElementById('amp-limit-val').innerText = dev.limit || 16;
    }
  }
}

// Close Modal (Admin Mode)
document.getElementById('close-modal-btn').onclick = () => {
  document.getElementById('control-modal').classList.add('hidden');
  selectedDeviceId = null;
  lastKnownAdminLimit = null; // Reset limit sync logic
  if (historyChart) {
    historyChart.destroy();
    historyChart = null;
  }
};

// UI range input updater
function updateAmpValueLabel(val) {
  document.getElementById('amp-limit-val').innerText = val;
}

// Send HTTP API Command to specific EVSE via WS Server
async function sendControlCommand(action, targetId = null) {
  const activeId = targetId || selectedDeviceId;
  if (!activeId) return;
  
  let command = 'set_state';
  let value = action === 'start' ? 'STATE_C' : 'STATE_B';

  try {
    const res = await fetch(`${apiBase}/api/devices/${activeId}/control`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ command, value })
    });
    const result = await res.json();
    if (result.success) {
      showModalToast(`ส่งคำสั่ง ${action === 'start' ? 'เริ่มจ่ายกระแสไฟฟ้า' : 'หยุดจ่ายกระแสไฟฟ้า'} สำเร็จ!`, true);
    } else {
      showModalToast(`เกิดข้อผิดพลาด: ${result.error}`, false);
    }
  } catch (err) {
    showModalToast(`ไม่สามารถเชื่อมต่อเซิร์ฟเวอร์: ${err.message}`, false);
  }
}

// Send Limit Amp Command
async function applyAmpLimit(targetId = null, inputElementId = 'amp-limit-range') {
  const activeId = targetId || selectedDeviceId;
  if (!activeId) return;
  const ampValue = parseInt(document.getElementById(inputElementId).value);

  try {
    const res = await fetch(`${apiBase}/api/devices/${activeId}/control`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ command: 'limit_current', value: ampValue })
    });
    const result = await res.json();
    if (result.success) {
      showModalToast(`ตั้งค่าขีดจำกัดกระแสไฟ ${ampValue}A สำเร็จ!`, true);
      // Keep modal open, do NOT close it!
    } else {
      showModalToast(`เกิดข้อผิดพลาด: ${result.error}`, false);
    }
  } catch (err) {
    showModalToast(`ไม่สามารถเชื่อมต่อเซิร์ฟเวอร์: ${err.message}`, false);
  }
}

// View history metrics charts (Admin & Resident Mode)
async function showDeviceHistory(deviceId, canvasId = 'history-chart') {
  selectedDeviceId = deviceId;

  try {
    const res = await fetch(`${apiBase}/api/devices/${deviceId}/logs?limit=50`);
    const logs = await res.json();

    const labels = logs.map(log => new Date(log.timestamp).toLocaleTimeString());
    const currents = logs.map(log => parseFloat(log.current));
    const voltages = logs.map(log => parseFloat(log.voltage));

    if (historyChart) {
      historyChart.destroy();
    }

    const ctx = document.getElementById(canvasId).getContext('2d');
    
    // Create stunning modern gradient glows
    const currentGrad = ctx.createLinearGradient(0, 0, 0, 400);
    currentGrad.addColorStop(0, 'rgba(16, 185, 129, 0.4)');
    currentGrad.addColorStop(1, 'rgba(16, 185, 129, 0.0)');

    const voltGrad = ctx.createLinearGradient(0, 0, 0, 400);
    voltGrad.addColorStop(0, 'rgba(59, 130, 246, 0.2)');
    voltGrad.addColorStop(1, 'rgba(59, 130, 246, 0.0)');

    historyChart = new Chart(ctx, {
      type: 'line',
      data: {
        labels: labels,
        datasets: [
          {
            label: 'กระแสไฟฟ้า (Current - A)',
            data: currents,
            borderColor: '#10b981',
            backgroundColor: currentGrad,
            borderWidth: 3,
            fill: true,
            tension: 0.4,
            pointRadius: 0,
            pointHoverRadius: 6,
            yAxisID: 'y-current',
          },
          {
            label: 'แรงดันไฟฟ้า (Voltage - V)',
            data: voltages,
            borderColor: '#3b82f6',
            backgroundColor: voltGrad,
            borderWidth: 2,
            fill: true,
            tension: 0.4,
            pointRadius: 0,
            pointHoverRadius: 6,
            yAxisID: 'y-voltage',
          }
        ]
      },
      options: {
        responsive: true,
        maintainAspectRatio: false,
        interaction: {
          mode: 'index',
          intersect: false
        },
        plugins: {
          legend: {
            labels: {
              color: '#9ca3af',
              font: { family: 'Outfit', size: 12 }
            }
          },
          tooltip: {
            backgroundColor: '#141621',
            titleColor: '#c084fc',
            titleFont: { family: 'Outfit', weight: 'bold' },
            bodyColor: '#f3f4f6',
            bodyFont: { family: 'Outfit' },
            borderColor: 'rgba(255, 255, 255, 0.08)',
            borderWidth: 1,
            padding: 12,
            cornerRadius: 10,
            displayColors: true
          }
        },
        scales: {
          x: {
            grid: {
              color: 'rgba(255, 255, 255, 0.03)',
              drawTicks: false
            },
            ticks: {
              color: '#9ca3af',
              font: { family: 'Outfit', size: 10 }
            }
          },
          'y-current': {
            type: 'linear',
            position: 'left',
            grid: {
              color: 'rgba(255, 255, 255, 0.03)',
              drawTicks: false
            },
            ticks: {
              color: '#10b981',
              font: { family: 'Outfit', weight: '600' }
            },
            title: { display: true, text: 'Current (A)', color: '#10b981', font: { weight: 'bold' } },
            min: 0,
            max: 35
          },
          'y-voltage': {
            type: 'linear',
            position: 'right',
            grid: {
              drawOnChartArea: false // prevent overlapping grid lines
            },
            ticks: {
              color: '#3b82f6',
              font: { family: 'Outfit', weight: '600' }
            },
            title: { display: true, text: 'Voltage (V)', color: '#3b82f6', font: { weight: 'bold' } },
            min: 180,
            max: 260
          }
        }
      }
    });

    // Populate initial diagnostics from last log entry on click
    if (logs.length > 0 && !isResidentMode) {
      const lastLog = logs[logs.length - 1];
      updateDiagnosticsUI({
        limit: lastLog.current_limit,
        duty: lastLog.duty_cycle,
        cp_min: lastLog.cp_min_volt,
        cp_max: lastLog.cp_max_volt,
        cp_in_min: lastLog.cp_input_min_volt,
        cp_in_max: lastLog.cp_input_max_volt,
        allowed: lastLog.charging_allowed,
        started: lastLog.charge_started
      });
    }

  } catch (err) {
    console.error('Failed to load device logs for chart:', err);
  }
}

// Helper to update hardware & software diagnostics metrics on the Admin Panel
function updateDiagnosticsUI(data) {
  if (!data) return;
  document.getElementById('diag-limit').innerText = `${parseFloat(data.limit || 0).toFixed(1)} A`;
  document.getElementById('diag-duty').innerText = `${parseFloat(data.duty || 0).toFixed(1)} %`;
  document.getElementById('diag-cp-volt').innerText = `${parseFloat(data.cp_min || 0).toFixed(2)} V / ${parseFloat(data.cp_max || 0).toFixed(2)} V`;
  document.getElementById('diag-cp-input').innerText = `${parseFloat(data.cp_in_min || 0).toFixed(2)} V / ${parseFloat(data.cp_in_max || 0).toFixed(2)} V`;

  const allowedEl = document.getElementById('diag-allowed');
  allowedEl.innerText = data.allowed ? 'อนุมัติชาร์จ (Allowed)' : 'ระงับชาร์จ (Blocked)';
  allowedEl.className = 'diag-value ' + (data.allowed ? 'allowed-true' : 'allowed-false');

  const startedEl = document.getElementById('diag-started');
  startedEl.innerText = data.started ? 'กำลังชาร์จจริง (Active)' : 'ไม่มีการจ่ายไฟ (Idle)';
  startedEl.className = 'diag-value ' + (data.started ? 'active-true' : 'active-false');

  // Sync Admin range slider if the telemetry limit changed externally or if the slider currently matches telemetry
  const adminSlider = document.getElementById('amp-limit-range');
  const adminLabel = document.getElementById('amp-limit-val');
  if (adminSlider && adminLabel) {
    const newLimit = Math.round(data.limit || 16);
    const telemetryChanged = (lastKnownAdminLimit !== null && lastKnownAdminLimit !== newLimit);
    if (telemetryChanged || adminSlider.value == newLimit || lastKnownAdminLimit === null) {
      adminSlider.value = newLimit;
      adminLabel.innerText = newLimit;
    }
    lastKnownAdminLimit = newLimit;
  }
}

// Reset diagnostics UI labels
function resetDiagnosticsUI() {
  document.getElementById('diag-limit').innerText = '-- A';
  document.getElementById('diag-duty').innerText = '-- %';
  document.getElementById('diag-cp-volt').innerText = '-- V / -- V';
  document.getElementById('diag-cp-input').innerText = '-- V / -- V';
  const allowedEl = document.getElementById('diag-allowed');
  allowedEl.innerText = '--';
  allowedEl.className = 'diag-value';
  const startedEl = document.getElementById('diag-started');
  startedEl.innerText = '--';
  startedEl.className = 'diag-value';
}

// Global Custom Toast Notification
function showModalToast(message, isSuccess = true) {
  const toast = document.getElementById('modal-toast');
  if (!toast) return;
  toast.innerText = message;
  
  if (isSuccess) {
    toast.style.background = 'rgba(16, 185, 129, 0.95)';
    toast.style.boxShadow = '0 6px 20px rgba(0, 0, 0, 0.4), 0 0 15px rgba(16, 185, 129, 0.4)';
  } else {
    toast.style.background = 'rgba(239, 68, 68, 0.95)';
    toast.style.boxShadow = '0 6px 20px rgba(0, 0, 0, 0.4), 0 0 15px rgba(239, 68, 68, 0.4)';
  }
  
  toast.classList.remove('hidden');
  
  // Clear any existing timeout
  if (window.toastTimeout) {
    clearTimeout(window.toastTimeout);
  }
  
  window.toastTimeout = setTimeout(() => {
    toast.classList.add('hidden');
  }, 2500);
}

// Add telemetry data to chart in real-time
function updateChartData(data) {
  if (!historyChart) return;
  
  const timeStr = new Date(data.timestamp).toLocaleTimeString();
  
  // Add new data point
  historyChart.data.labels.push(timeStr);
  historyChart.data.datasets[0].data.push(parseFloat(data.current));
  historyChart.data.datasets[1].data.push(parseFloat(data.voltage));
  
  // Maintain max 50 points
  if (historyChart.data.labels.length > 50) {
    historyChart.data.labels.shift();
    historyChart.data.datasets[0].data.shift();
    historyChart.data.datasets[1].data.shift();
  }
  
  historyChart.update('none'); // Update without full recalculation/transition
}

// ====================================================================
// 📱 RESIDENT MODE CONTROLLER LOGIC
// ====================================================================

// Helper to trace back the start energy of the current active session
function findCurrentSessionStartEnergy(logs) {
  if (!logs || logs.length === 0) return null;
  
  // If the newest log (the last element of logs) is not actively charging, then there is no active session
  const latestLog = logs[logs.length - 1];
  const isCurrentlyCharging = latestLog.charge_started || latestLog.state === 'STATE_C';
  if (!isCurrentlyCharging) return null;

  let startEnergy = parseFloat(latestLog.energy_kwh || 0);

  // Loop back (newest to oldest) to find the first log where charging started
  for (let i = logs.length - 1; i >= 0; i--) {
    const log = logs[i];
    const isCharging = log.charge_started || log.state === 'STATE_C';
    if (isCharging) {
      startEnergy = parseFloat(log.energy_kwh || 0);
    } else {
      break; // Found the break between sessions
    }
  }
  return startEnergy;
}

// Fetch single device status from database on start
async function syncResidentDevice() {
  try {
    const res = await fetch(`${apiBase}/api/devices`);
    const dbDevices = await res.json();
    const myDevice = dbDevices.find(dev => dev.device_id === residentDeviceId);

    if (myDevice) {
      setResidentStatusChip(myDevice.status === 'ONLINE');
      residentUserControlEnabled = myDevice.user_control_enabled;

      // Fetch logs to analyze the current session and starting energy
      const logsRes = await fetch(`${apiBase}/api/devices/${residentDeviceId}/logs?limit=100`);
      const logs = await logsRes.json();
      const lastLog = logs[logs.length - 1] || { state: 'STATE_A', voltage: 0, current: 0, energy_kwh: 0, current_limit: 16 };
      
      // Determine the session starting energy baseline
      residentSessionStartEnergy = findCurrentSessionStartEnergy(logs);
      
      lastResidentData = {
        status: myDevice.status,
        state: lastLog.state,
        voltage: lastLog.voltage,
        current: lastLog.current,
        power: (lastLog.voltage * lastLog.current) / 1000.0,
        energy_kwh: lastLog.energy_kwh,
        limit: lastLog.current_limit,
        cp_in_max: lastLog.cp_input_max_volt
      };

      updateResidentUI(lastResidentData);
    }

    // Destroy chart if switching to resident mode
    if (historyChart) {
      historyChart.destroy();
      historyChart = null;
    }

  } catch (err) {
    console.error('Failed to sync resident device:', err);
  }
}

// Update Resident Screen DOM elements
function updateResidentUI(data) {
  const isOnline = data.status === 'ONLINE';
  setResidentStatusChip(isOnline);

  // 1. Title Device Id
  document.getElementById('res-header-device').innerText = `ตู้ชาร์จหมายเลข: ${residentDeviceId}`;

  // 1.5 Input CP Connection status badge update
  const inputDot = document.getElementById('res-input-dot');
  const inputText = document.getElementById('res-input-text');
  if (inputDot && inputText) {
    const isInputConnected = isOnline && (parseFloat(data.cp_in_max || 0) > 2.0);
    if (isInputConnected) {
      inputDot.style.background = '#10b981';
      inputDot.style.boxShadow = '0 0 8px #10b981';
      inputText.innerText = 'เสียบสายแล้ว';
      inputText.style.color = '#10b981';
    } else {
      inputDot.style.background = '#9ca3af';
      inputDot.style.boxShadow = 'none';
      inputText.innerText = 'ยังไม่เสียบสาย';
      inputText.style.color = '#9ca3af';
    }
  }

  // 2. Circular Gauge State Class
  const gauge = document.getElementById('res-circle-gauge');
  gauge.className = 'circle-gauge'; // reset
  if (isOnline) {
    gauge.classList.add(`state-${data.state.replace('STATE_', '')}`);
    document.getElementById('res-state-text').innerText = formatStateLabel(data.state);
    document.getElementById('res-power-text').innerText = `${parseFloat(data.power).toFixed(2)} kW`;
  } else {
    gauge.classList.add('state-A');
    document.getElementById('res-state-text').innerText = 'ออฟไลน์ (Offline)';
    document.getElementById('res-power-text').innerText = '0.00 kW';
  }

  // 3. Electrical grid values
  document.getElementById('res-volt-val').innerText = isOnline ? parseFloat(data.voltage).toFixed(1) : '0.0';
  document.getElementById('res-curr-val').innerText = isOnline ? parseFloat(data.current).toFixed(2) : '0.00';

  // 4. Energy Metrics & Cost Calculator (4.5 Baht per unit for the CURRENT session)
  let sessionEnergy = 0.0;
  if (isOnline && residentSessionStartEnergy !== null) {
    const currentEnergy = parseFloat(data.energy_kwh || 0);
    sessionEnergy = Math.max(0.0, currentEnergy - residentSessionStartEnergy);
  }
  
  const cost = sessionEnergy * 4.5;
  document.getElementById('res-energy-consumed').innerText = sessionEnergy.toFixed(3);
  document.getElementById('res-cost-val').innerText = cost.toFixed(2);

  // 5. Hide/show actions based on user control enabled setting
  const actionsContainer = document.getElementById('res-actions-container');
  const disabledBanner = document.getElementById('res-control-disabled-banner');
  if (residentUserControlEnabled) {
    actionsContainer.classList.remove('hidden');
    disabledBanner.classList.add('hidden');
  } else {
    actionsContainer.classList.add('hidden');
    disabledBanner.classList.remove('hidden');
  }

  // 6. Sync Resident range slider if the telemetry limit changed externally or if the slider currently matches telemetry
  const slider = document.getElementById('res-amp-range');
  const label = document.getElementById('res-amp-label');
  if (slider && label) {
    const newLimit = Math.round(data.limit || 16);
    const telemetryChanged = (lastKnownResidentLimit !== null && lastKnownResidentLimit !== newLimit);
    if (telemetryChanged || slider.value == newLimit || lastKnownResidentLimit === null) {
      slider.value = newLimit;
      label.innerText = newLimit;
    }
    lastKnownResidentLimit = newLimit;
  }
}

// Bind Resident DOM event listeners
function bindResidentEvents() {
  document.getElementById('res-btn-start').onclick = () => {
    sendControlCommand('start', residentDeviceId);
  };

  document.getElementById('res-btn-stop').onclick = () => {
    sendControlCommand('stop', residentDeviceId);
  };

  const slider = document.getElementById('res-amp-range');
  const label = document.getElementById('res-amp-label');
  if (slider && label) {
    slider.oninput = () => {
      label.innerText = slider.value;
    };
  }

  document.getElementById('res-btn-apply-amp').onclick = () => {
    applyAmpLimit(residentDeviceId, 'res-amp-range');
  };
}

// Centralized Helper to update Resident status chip (ONLINE/OFFLINE) styling dynamically
function setResidentStatusChip(isOnline) {
  const indicator = document.getElementById('res-ws-indicator');
  const textLabel = document.getElementById('res-ws-text');
  const chip = document.querySelector('.res-status-chip');
  
  if (indicator) {
    indicator.className = `status-indicator ${isOnline ? 'online' : 'offline'}`;
  }
  if (textLabel) {
    textLabel.innerText = isOnline ? 'ONLINE' : 'OFFLINE';
  }
  if (chip) {
    if (isOnline) {
      chip.classList.remove('offline');
    } else {
      chip.classList.add('offline');
    }
  }
}

// Open Audit & Log Modal
async function openAuditModal(event, deviceId) {
  event.stopPropagation();
  
  const modal = document.getElementById('audit-modal');
  document.getElementById('audit-device-id').innerText = deviceId;
  
  // Show Loading / Blank state
  document.getElementById('audit-total-energy').innerText = '0.000 kWh';
  document.getElementById('audit-total-sessions').innerText = '0 ครั้ง';
  document.getElementById('audit-total-duration').innerText = '0 ชม. 0 นาที';
  document.getElementById('audit-table-body').innerHTML = `
    <tr>
      <td colspan="6" style="text-align: center; color: var(--text-secondary); padding: 30px;">กำลังโหลดประวัติ...</td>
    </tr>
  `;
  
  modal.classList.remove('hidden');
  
  try {
    const res = await fetch(`${apiBase}/api/devices/${deviceId}/sessions`);
    const sessions = await res.json();
    
    // Check if the device is currently actively charging right now
    const dev = devicesMap.get(deviceId);
    const isCurrentlyActive = dev && dev.status === 'ONLINE' && (dev.state === 'STATE_C' || dev.started);
    
    // Render
    const tbody = document.getElementById('audit-table-body');
    if (sessions.length === 0) {
      tbody.innerHTML = `
        <tr>
          <td colspan="6" style="text-align: center; color: var(--text-secondary); padding: 30px;">ไม่พบประวัติกิจกรรมการจ่ายชาร์จไฟ</td>
        </tr>
      `;
      return;
    }
    
    let totalDurationMs = 0;
    let totalEnergyConsumed = 0;
    
    tbody.innerHTML = '';
    sessions.forEach((s, index) => {
      // The latest session (index 0) is marked as active if device is currently charging
      const isLatestActive = isCurrentlyActive && (index === 0);
      
      const startTime = new Date(s.startTime);
      const endTimeVal = isLatestActive ? new Date() : new Date(s.endTime);
      
      const durationMs = endTimeVal - startTime;
      totalDurationMs += durationMs;
      
      const durationMin = Math.round(durationMs / 60000);
      const hours = Math.floor(durationMin / 60);
      const mins = durationMin % 60;
      const durationStr = `${hours > 0 ? hours + ' ชม. ' : ''}${mins} นาที`;
      
      totalEnergyConsumed += s.energyConsumed;
      
      const endTimeText = isLatestActive 
        ? '<span class="status-indicator online" style="display:inline-block; vertical-align:middle; width:8px; height:8px; border-radius:50%; background:#10b981; margin-right:6px; box-shadow: 0 0 8px #10b981;"></span>กำลังชาร์จ...' 
        : new Date(s.endTime).toLocaleString('th-TH');
      
      // Render limit changes timeline if there are multiple current limit updates
      let limitHTML = `<strong>${s.maxLimit} A</strong>`;
      if (s.limitChanges && s.limitChanges.length > 1) {
        limitHTML = `<div class="limit-timeline" style="font-size: 0.8rem; text-align: left; display: flex; flex-direction: column; gap: 4px; border-left: 2px dashed rgba(192, 132, 252, 0.4); padding-left: 8px;">`;
        s.limitChanges.forEach((ch, idx) => {
          const chTime = new Date(ch.time).toLocaleTimeString('th-TH', { hour: '2-digit', minute: '2-digit', second: '2-digit' });
          if (idx === 0) {
            limitHTML += `<div><i class="fa-solid fa-play" style="font-size: 0.65rem; color: #10b981; margin-right: 4px;"></i> เริ่ม: <strong>${ch.limit} A</strong></div>`;
          } else {
            limitHTML += `<div><i class="fa-solid fa-clock" style="font-size: 0.65rem; color: #c084fc; margin-right: 4px;"></i> ${chTime}: <strong>${ch.limit} A</strong></div>`;
          }
        });
        limitHTML += `</div>`;
      }

      const tr = document.createElement('tr');
      tr.innerHTML = `
        <td><strong>#${sessions.length - index}</strong></td>
        <td>${startTime.toLocaleString('th-TH')}</td>
        <td>${endTimeText}</td>
        <td>${durationStr}</td>
        <td style="color: var(--color-green); font-weight: 600;">${s.energyConsumed.toFixed(3)} kWh (หน่วย)</td>
        <td>${limitHTML}</td>
      `;
      tbody.appendChild(tr);
    });
    
    // Summarize
    document.getElementById('audit-total-energy').innerText = `${totalEnergyConsumed.toFixed(3)} kWh`;
    document.getElementById('audit-total-sessions').innerText = `${sessions.length} ครั้ง`;
    
    const totalDurationMin = Math.round(totalDurationMs / 60000);
    const totHours = Math.floor(totalDurationMin / 60);
    const totMins = totalDurationMin % 60;
    document.getElementById('audit-total-duration').innerText = `${totHours} ชม. ${totMins} นาที`;
    
  } catch (err) {
    console.error('Failed to load sessions from API:', err);
    document.getElementById('audit-table-body').innerHTML = `
      <tr>
        <td colspan="6" style="text-align: center; color: var(--color-red); padding: 30px;">ไม่สามารถดึงข้อมูลประวัติย้อนหลังได้: ${err.message}</td>
      </tr>
    `;
  }
}

// Close Audit Modal
function closeAuditModal() {
  document.getElementById('audit-modal').classList.add('hidden');
}

// Initial Run
window.onload = () => {
  if (isResidentMode) {
    // Hide Admin layout and reveal Resident mobile layout
    document.getElementById('admin-view').classList.add('hidden');
    document.getElementById('resident-view').classList.remove('hidden');
    
    // Bind buttons
    bindResidentEvents();
    
    // Connect WS and poll database
    connectWebSocket();
  } else {
    // Standard Admin Grid Mode
    initializeDeviceGrid();
    connectWebSocket();
  }
};

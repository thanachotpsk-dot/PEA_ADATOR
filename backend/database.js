const { Pool } = require('pg');
require('dotenv').config();

const pool = new Pool({
  user: process.env.DB_USER,
  host: process.env.DB_HOST,
  database: process.env.DB_NAME,
  password: process.env.DB_PASSWORD,
  port: parseInt(process.env.DB_PORT || '5432'),
});

// Initialize tables if they don't exist
async function initDatabase() {
  const client = await pool.connect();
  try {
    console.log('Connecting to PostgreSQL...');
    
    // Create devices table to keep track of all 10 EVSE units
    await client.query(`
      CREATE TABLE IF NOT EXISTS evse_devices (
        device_id VARCHAR(50) PRIMARY KEY,
        device_name VARCHAR(100),
        status VARCHAR(20) DEFAULT 'OFFLINE',
        last_seen TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP
      );
    `);

    // Schema migration for user_control_enabled
    await client.query(`
      ALTER TABLE evse_devices ADD COLUMN IF NOT EXISTS user_control_enabled BOOLEAN DEFAULT TRUE;
    `);

    // Create logs table for continuous tracking (V, A, W, kWh, charging State)
    await client.query(`
      CREATE TABLE IF NOT EXISTS evse_logs (
        id SERIAL PRIMARY KEY,
        device_id VARCHAR(50) REFERENCES evse_devices(device_id) ON DELETE CASCADE,
        state VARCHAR(20),
        voltage NUMERIC(6,2),
        current NUMERIC(5,2),
        power NUMERIC(7,2),
        energy_kwh NUMERIC(10,3),
        timestamp TIMESTAMPTZ DEFAULT CURRENT_TIMESTAMP
      );
    `);

    // Schema migrations for new diagnostic fields
    await client.query(`
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS cp_min_volt NUMERIC(4,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS cp_max_volt NUMERIC(4,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS cp_input_min_volt NUMERIC(4,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS cp_input_max_volt NUMERIC(4,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS duty_cycle NUMERIC(5,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS current_limit NUMERIC(4,2);
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS charging_allowed BOOLEAN;
      ALTER TABLE evse_logs ADD COLUMN IF NOT EXISTS charge_started BOOLEAN;
    `);

    console.log('Database tables verified/created successfully.');
  } catch (err) {
    console.error('Error initializing database tables:', err);
    throw err;
  } finally {
    client.release();
  }
}

// Log new data from EVSE
async function logChargingData(
  deviceId, state, voltage, current, power, energyKwh,
  cpMin, cpMax, cpInMin, cpInMax, duty, limit, allowed, started
) {
  const client = await pool.connect();
  try {
    await client.query('BEGIN');

    // Ensure device is registered and updated to ONLINE status
    await client.query(`
      INSERT INTO evse_devices (device_id, device_name, status, last_seen)
      VALUES ($1, $2, 'ONLINE', NOW())
      ON CONFLICT (device_id) 
      DO UPDATE SET status = 'ONLINE', last_seen = NOW();
    `, [deviceId, `Device ${deviceId}`]);

    // Insert log entry with diagnostic metrics
    await client.query(`
      INSERT INTO evse_logs (
        device_id, state, voltage, current, power, energy_kwh,
        cp_min_volt, cp_max_volt, cp_input_min_volt, cp_input_max_volt,
        duty_cycle, current_limit, charging_allowed, charge_started
      )
      VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14);
    `, [
      deviceId, state, voltage, current, power, energyKwh,
      cpMin, cpMax, cpInMin, cpInMax, duty, limit, allowed, started
    ]);

    await client.query('COMMIT');
  } catch (err) {
    await client.query('ROLLBACK');
    console.error(`Failed to log data for ${deviceId}:`, err);
    throw err;
  } finally {
    client.release();
  }
}

// Update device status to offline
async function setDeviceOffline(deviceId) {
  try {
    await pool.query(`
      UPDATE evse_devices 
      SET status = 'OFFLINE' 
      WHERE device_id = $1;
    `, [deviceId]);
    console.log(`Device ${deviceId} marked as OFFLINE`);
  } catch (err) {
    console.error(`Failed to set device ${deviceId} offline:`, err);
  }
}

// Get all devices
async function getAllDevices() {
  const res = await pool.query('SELECT * FROM evse_devices ORDER BY last_seen DESC');
  return res.rows;
}

// Get logs for a device
async function getDeviceLogs(deviceId, limit = 100, chargingOnly = false) {
  let queryText = `
    SELECT * FROM evse_logs 
    WHERE device_id = $1 
  `;
  if (chargingOnly) {
    queryText += ` AND (state = 'STATE_C' OR charge_started = true) `;
  }
  queryText += `
    ORDER BY timestamp DESC 
    LIMIT $2
  `;
  const res = await pool.query(queryText, [deviceId, limit]);
  return res.rows.reverse(); // Return in chronological order
}

// Update device user control setting
async function updateUserControl(deviceId, enabled) {
  try {
    await pool.query(`
      UPDATE evse_devices 
      SET user_control_enabled = $2 
      WHERE device_id = $1;
    `, [deviceId, enabled]);
    console.log(`Device ${deviceId} user_control_enabled set to ${enabled}`);
  } catch (err) {
    console.error(`Failed to update user control for device ${deviceId}:`, err);
    throw err;
  }
}

// Reset all device statuses to OFFLINE on startup to avoid stale states
async function resetAllDevicesOffline() {
  try {
    await pool.query("UPDATE evse_devices SET status = 'OFFLINE';");
    console.log("All device statuses reset to OFFLINE on server startup.");
  } catch (err) {
    console.error("Failed to reset device statuses to OFFLINE:", err);
  }
}

// Reconstruct and get charging sessions for a specific device
async function getDeviceSessions(deviceId) {
  try {
    // Query charging logs, limit 5000 to cover up to 4+ hours of active charging history.
    const res = await pool.query(`
      SELECT timestamp, energy_kwh, current_limit, state, charge_started
      FROM evse_logs
      WHERE device_id = $1 AND (state = 'STATE_C' OR charge_started = true)
      ORDER BY timestamp ASC
      LIMIT 5000
    `, [deviceId]);

    const rows = res.rows;
    const sessions = [];
    let currentSession = null;
    const maxGapMs = 90000; // 90 seconds gap splits sessions

    for (let i = 0; i < rows.length; i++) {
      const row = rows[i];
      const logTime = new Date(row.timestamp);
      const energy = parseFloat(row.energy_kwh || 0);
      const limit = parseInt(row.current_limit || 16);

      if (!currentSession) {
        currentSession = {
          startTime: logTime,
          endTime: logTime,
          startEnergy: energy,
          endEnergy: energy,
          maxLimit: limit,
          lastLogTime: logTime,
          limitChanges: [
            { time: logTime.toISOString(), limit: limit }
          ]
        };
      } else {
        const gap = logTime - currentSession.lastLogTime;
        if (gap > maxGapMs) {
          // Gap detected: push previous session and start a new one
          sessions.push({
            startTime: currentSession.startTime.toISOString(),
            endTime: currentSession.endTime.toISOString(),
            durationMin: Math.max(0, Math.round((currentSession.endTime - currentSession.startTime) / 60000)),
            energyConsumed: parseFloat(Math.max(0, currentSession.endEnergy - currentSession.startEnergy).toFixed(3)),
            maxLimit: currentSession.maxLimit,
            limitChanges: currentSession.limitChanges
          });
          
          currentSession = {
            startTime: logTime,
            endTime: logTime,
            startEnergy: energy,
            endEnergy: energy,
            maxLimit: limit,
            lastLogTime: logTime,
            limitChanges: [
              { time: logTime.toISOString(), limit: limit }
            ]
          };
        } else {
          // Continue current session
          currentSession.endTime = logTime;
          currentSession.endEnergy = energy;
          if (limit > currentSession.maxLimit) {
            currentSession.maxLimit = limit;
          }
          
          // Track current limit changes inside the same session
          const lastChange = currentSession.limitChanges[currentSession.limitChanges.length - 1];
          if (lastChange && lastChange.limit !== limit) {
            currentSession.limitChanges.push({
              time: logTime.toISOString(),
              limit: limit
            });
          }
          
          currentSession.lastLogTime = logTime;
        }
      }
    }

    if (currentSession) {
      sessions.push({
        startTime: currentSession.startTime.toISOString(),
        endTime: currentSession.endTime.toISOString(),
        durationMin: Math.max(0, Math.round((currentSession.endTime - currentSession.startTime) / 60000)),
        energyConsumed: parseFloat(Math.max(0, currentSession.endEnergy - currentSession.startEnergy).toFixed(3)),
        maxLimit: currentSession.maxLimit,
        limitChanges: currentSession.limitChanges
      });
    }

    return sessions.reverse(); // Return with latest session first
  } catch (err) {
    console.error(`Failed to get device sessions for ${deviceId}:`, err);
    throw err;
  }
}

module.exports = {
  initDatabase,
  logChargingData,
  setDeviceOffline,
  getAllDevices,
  getDeviceLogs,
  getDeviceSessions,
  updateUserControl,
  resetAllDevicesOffline,
  pool
};

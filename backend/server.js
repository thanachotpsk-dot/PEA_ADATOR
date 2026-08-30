import { Elysia, t } from 'elysia';
import { swagger } from '@elysiajs/swagger';
import { cors } from '@elysiajs/cors';
import { 
  initDatabase, 
  logChargingData, 
  setDeviceOffline, 
  getAllDevices, 
  getDeviceLogs,
  getDeviceSessions,
  updateUserControl,
  resetAllDevicesOffline
} from './database';

require('dotenv').config();

const port = parseInt(process.env.PORT || '8080');

// Maps to track active connections: device_id -> ws client
const activeChargers = new Map();

const app = new Elysia()
  // 1. Enable CORS for all origins
  .use(cors())
  
  // 2. Enable Swagger OpenAPI documentation at /swagger
  .use(swagger({
    path: '/swagger',
    documentation: {
      info: {
        title: 'PEA Smart EVSE API Documentation',
        version: '1.0.0',
        description: 'ระบบจัดการและส่งข้อมูลสั่งการเครื่องชาร์จไฟฟ้าจำลอง สำหรับโครงการ PEA'
      }
    }
  }))

  // 3. Serve Frontend Static files using Bun's native high-speed file serving
  .get('/', () => Bun.file('../frontend/index.html'))
  .get('/style.css', () => Bun.file('../frontend/style.css'))
  .get('/app.js', () => Bun.file('../frontend/app.js'))

  // 4. REST APIs
  .get('/api/devices', async () => {
    return await getAllDevices();
  }, {
    detail: {
      tags: ['Devices'],
      summary: 'Get all registered EVSE devices and their statuses'
    }
  })

  .get('/api/devices/:deviceId/logs', async ({ params, query }) => {
    const limit = query.limit ? parseInt(query.limit) : 100;
    const chargingOnly = query.charging === 'true';
    return await getDeviceLogs(params.deviceId, limit, chargingOnly);
  }, {
    query: t.Object({
      limit: t.Optional(t.String()),
      charging: t.Optional(t.String())
    }),
    params: t.Object({
      deviceId: t.String()
    }),
    detail: {
      tags: ['Devices'],
      summary: 'Get historical telemetry logs for a specific device'
    }
  })
  
  .get('/api/devices/:deviceId/sessions', async ({ params }) => {
    return await getDeviceSessions(params.deviceId);
  }, {
    params: t.Object({
      deviceId: t.String()
    }),
    detail: {
      tags: ['Devices'],
      summary: 'Get reconstructed charging sessions for a specific device'
    }
  })

  .post('/api/devices/:deviceId/control', ({ params, body, set }) => {
    const { deviceId } = params;
    const { command, value } = body;

    console.log(`Sending command: ${command} (${value}) to device: ${deviceId}`);

    const wsClient = activeChargers.get(deviceId);
    if (!wsClient) {
      set.status = 404;
      return { error: `EVSE device ${deviceId} is currently offline or unreachable.` };
    }

    // Send control command via WebSocket to the ESP32
    wsClient.send(JSON.stringify({
      type: 'control',
      command,
      value
    }));

    return { success: true, message: `Command sent to device ${deviceId} successfully.` };
  }, {
    body: t.Object({
      command: t.String({ default: 'set_state' }),
      value: t.Any({ default: 'STATE_C' })
    }),
    params: t.Object({
      deviceId: t.String()
    }),
    detail: {
      tags: ['Control'],
      summary: 'Send a command (State change / Amp limit) to EVSE via WebSocket connection'
    }
  })

  .post('/api/devices/:deviceId/user-control', async ({ params, body }) => {
    const { deviceId } = params;
    const { userControlEnabled } = body;

    console.log(`Setting user control enabled = ${userControlEnabled} for device: ${deviceId}`);

    // 1. Update database
    await updateUserControl(deviceId, userControlEnabled);

    // 2. Broadcast user control update to all connected frontends
    app.server.publish('telemetry_broadcast', JSON.stringify({
      type: 'user_control_broadcast',
      device_id: deviceId,
      user_control_enabled: userControlEnabled
    }));

    return { success: true, message: `User control ${userControlEnabled ? 'enabled' : 'disabled'} for device ${deviceId}.` };
  }, {
    body: t.Object({
      userControlEnabled: t.Boolean()
    }),
    params: t.Object({
      deviceId: t.String()
    }),
    detail: {
      tags: ['Control'],
      summary: 'Toggle user control permission for a specific EVSE unit'
    }
  })

  // 5. Bun-Optimized WebSockets Handling
  .ws('/ws', {
    query: t.Object({
      role: t.String(),
      device_id: t.Optional(t.String())
    }),
    open(ws) {
      const { role, device_id } = ws.data.query;
      console.log(`New WS connection. Role: ${role}, Device: ${device_id || 'N/A'}`);

      if (role === 'charger' && device_id) {
        // Register the ESP32 WebSocket client
        activeChargers.set(device_id, ws);
        console.log(`EVSE device ${device_id} connected successfully.`);
      } else if (role === 'frontend') {
        // Subscribe the browser client to telemetry broadcasts
        ws.subscribe('telemetry_broadcast');
        console.log(`Web browser frontend client subscribed to broadcasts.`);
      }
    },
    async message(ws, message) {
      const { role, device_id } = ws.data.query;
      try {
        let data;
        if (typeof message === 'object' && message !== null) {
          data = message;
        } else if (typeof message === 'string') {
          const trimmed = message.trim();
          if (trimmed.startsWith('{') || trimmed.startsWith('[')) {
            data = JSON.parse(trimmed);
          } else {
            console.log(`[WS] Received non-JSON string message: ${message}`);
            return;
          }
        } else {
          console.log(`[WS] Received message of unknown type (${typeof message}):`, message);
          return;
        }
        
        if (role === 'charger' && device_id && data.type === 'telemetry') {
          const { 
            state, voltage, current, power, energy_kwh,
            cp_min, cp_max, cp_in_min, cp_in_max,
            duty, limit, allowed, started
          } = data;
          
          // 1. Log to PostgreSQL with diagnostic metrics
          await logChargingData(
            device_id,
            state,
            parseFloat(voltage || 0),
            parseFloat(current || 0),
            parseFloat(power || 0),
            parseFloat(energy_kwh || 0),
            parseFloat(cp_min || 0),
            parseFloat(cp_max || 0),
            parseFloat(cp_in_min || 0),
            parseFloat(cp_in_max || 0),
            parseFloat(duty || 0),
            parseFloat(limit || 0),
            !!allowed,
            !!started
          );

          // 2. Broadcast telemetry including diagnostics to all frontend subscribers
          app.server.publish('telemetry_broadcast', JSON.stringify({
            type: 'telemetry_broadcast',
            device_id,
            state,
            voltage,
            current,
            power,
            energy_kwh,
            cp_min: parseFloat(cp_min || 0),
            cp_max: parseFloat(cp_max || 0),
            cp_in_min: parseFloat(cp_in_min || 0),
            cp_in_max: parseFloat(cp_in_max || 0),
            duty: parseFloat(duty || 0),
            limit: parseFloat(limit || 0),
            allowed: !!allowed,
            started: !!started,
            timestamp: new Date().toISOString()
          }));
        }
      } catch (err) {
        console.error(`Error parsing message:`, err);
      }
    },
    close(ws) {
      const { role, device_id } = ws.data.query;
      if (role === 'charger' && device_id) {
        activeChargers.delete(device_id);
        setDeviceOffline(device_id);
        console.log(`EVSE device ${device_id} disconnected.`);

        // Broadcast offline status to frontends
        app.server.publish('telemetry_broadcast', JSON.stringify({
          type: 'device_status',
          device_id,
          status: 'OFFLINE'
        }));
      } else if (role === 'frontend') {
        console.log(`Web browser frontend client disconnected.`);
      }
    }
  });

// Initialize database tables on startup
async function start() {
  try {
    await initDatabase();
    await resetAllDevicesOffline();
    app.listen(port);
    
    console.log(`=================================================`);
    console.log(`  ⚡ Bun + ElysiaJS Backend Server is running! ⚡`);
    console.log(`  Listening on port: ${port}`);
    console.log(`  API base URL:      http://localhost:${port}`);
    console.log(`  Swagger UI:        http://localhost:${port}/swagger`);
    console.log(`  WebSocket Path:    ws://localhost:${port}/ws`);
    console.log(`=================================================`);
  } catch (err) {
    console.error('Fatal: Server startup failed due to database error:', err);
    process.exit(1);
  }
}

start();

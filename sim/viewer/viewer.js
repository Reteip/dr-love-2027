// Dr Love 2027 – LED simulator viewer.
// URL parameters: ?scene=../scenes/sample&wled=192.168.4.1
import * as THREE from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';
import { EffectComposer } from 'three/addons/postprocessing/EffectComposer.js';
import { RenderPass } from 'three/addons/postprocessing/RenderPass.js';
import { UnrealBloomPass } from 'three/addons/postprocessing/UnrealBloomPass.js';
import { OutputPass } from 'three/addons/postprocessing/OutputPass.js';

const params = new URLSearchParams(location.search);
const sceneDir = (params.get('scene') || '../scenes/Defribilator_Proto').replace(/\/$/, '');
const $ = (id) => document.getElementById(id);

// ------------------------------------------------------------------ three.js setup
const renderer = new THREE.WebGLRenderer({ antialias: true });
renderer.setPixelRatio(window.devicePixelRatio);
renderer.setSize(innerWidth, innerHeight);
renderer.shadowMap.enabled = true;
renderer.shadowMap.type = THREE.PCFSoftShadowMap;
document.body.appendChild(renderer.domElement);

const scene3 = new THREE.Scene();
scene3.background = new THREE.Color(0x0b0b10);
const camera = new THREE.PerspectiveCamera(40, innerWidth / innerHeight, 1, 20000);
const controls = new OrbitControls(camera, renderer.domElement);
controls.enableDamping = true;

scene3.add(new THREE.HemisphereLight(0xffffff, 0x222233, 0.8));
const sun = new THREE.DirectionalLight(0xffffff, 0.9);
sun.position.set(900, 2000, 1100);
sun.target.position.set(0, 900, 0);
sun.castShadow = true;
sun.shadow.mapSize.set(2048, 2048);
Object.assign(sun.shadow.camera, { left: -1100, right: 1100, top: 1100, bottom: -1100, near: 100, far: 4000 });
sun.shadow.normalBias = 1;
scene3.add(sun);
scene3.add(sun.target);
const fill = new THREE.DirectionalLight(0xc3d8ff, 0.35);
fill.position.set(-900, 900, -600);
scene3.add(fill);

const composer = new EffectComposer(renderer);
composer.addPass(new RenderPass(scene3, camera));
const bloom = new UnrealBloomPass(new THREE.Vector2(innerWidth, innerHeight), 0.9, 0.4, 1.0);
composer.addPass(bloom);
composer.addPass(new OutputPass());

const world = new THREE.Group();   // holds everything in Fusion coordinates (mm)
scene3.add(world);

function resizeViewer() {
  const wide = innerWidth >= 640;
  const left = wide ? $('panel').getBoundingClientRect().right + 10 : 0;
  const ap = $('adminpanel').getBoundingClientRect();
  const width = innerWidth - left - (wide && ap.width ? innerWidth - ap.left + 10 : 0);
  renderer.domElement.style.position = 'absolute';
  renderer.domElement.style.left = `${left}px`;
  camera.aspect = width / innerHeight;
  camera.updateProjectionMatrix();
  renderer.setSize(width, innerHeight);
  composer.setSize(width, innerHeight);
}
addEventListener('resize', resizeViewer);
resizeViewer();

// ------------------------------------------------------------------ scene loading
let data, ledMesh, ledCount = 0, ledmap = null;
const partMaterials = [];
const controlMeshes = [];                      // real button heads from the CAD, see wiring.json controls
const lightParts = [];                         // meshes of non-WLED lights (COB)
const glowParts = [];                          // translucent covers that glow around a hidden strip
const triggerMeshes = [];
const heldLights = new Set();
const steadyLights = new Set();                 // test toggle: COB continuously on
let lamps = [];
let ledColors = new Float32Array(0);           // r,g,b 0..1 per LED (WLED index order)
const OFF = 0.06;

async function loadJSON(url) {
  const r = await fetch(url, { cache: 'no-store' });
  if (!r.ok) throw new Error(`${url}: ${r.status}`);
  return r.json();
}

async function loadScene() {
  data = await loadJSON(`${sceneDir}/scene.json`);
  try { ledmap = await loadJSON(`${sceneDir}/ledmap.json`); } catch { ledmap = null; }

  for (const m of data.meshes) {
    const g = new THREE.BufferGeometry();
    g.setAttribute('position', new THREE.Float32BufferAttribute(m.positions, 3));
    g.setIndex(m.indices);
    g.computeVertexNormals();
    const mat = new THREE.MeshStandardMaterial({
      color: new THREE.Color(...m.color), roughness: 0.6, metalness: 0.05, side: THREE.DoubleSide,
    });
    if (data.source === 'sample' && m.name === 'COB_borstzijde_schematisch') {
      mat.emissive.copy(mat.color);
      mat.emissiveIntensity = 1.5;
    }
    if (m.emissive) mat.emissive.setRGB(...m.emissive);
    if (m.name === 'Spiegel_acryl_d80') {
      mat.metalness = 0.85;
      mat.roughness = 0.18;
    }
    mat.userData.baseOpacity = m.opacity ?? 1;
    if (m.opacity !== undefined) {
      mat.transparent = true; mat.opacity = m.opacity; mat.depthWrite = false;
    }
    partMaterials.push(mat);
    const mesh = new THREE.Mesh(g, mat);
    mesh.name = m.name;
    mesh.castShadow = Boolean(data.wearer);
    mesh.receiveShadow = Boolean(data.wearer);
    world.add(mesh);
    if (m.light !== undefined) lightParts.push({ light: m.light, mesh, mat });
    if (m.glow) glowParts.push({ light: m.glow.light, mat: addGlow(mesh, m.glow) });
    if (m.trigger !== undefined) { mesh.userData.trigger = m.trigger; triggerMeshes.push(mesh); }
    if (m.control !== undefined) { mesh.userData.control = data.controls[m.control]; controlMeshes.push(mesh); }
  }
  setupLights();
  setupAed();
  if (data.wearer) {
    const floor = new THREE.Mesh(new THREE.CircleGeometry(480, 64),
      new THREE.MeshStandardMaterial({ color: 0x171820, roughness: 1 }));
    floor.position.z = -1;
    floor.receiveShadow = true;
    world.add(floor);
  }

  ledCount = data.leds.length;
  ledColors = new Float32Array(ledCount * 3).fill(OFF);
  const pitch = Math.min(...data.strips.filter(s => s.pitch_mm).map(s => s.pitch_mm), 8);
  const geo = new THREE.SphereGeometry(Math.max(1.5, pitch * 0.38), 10, 8);
  const mat = new THREE.MeshBasicMaterial({ toneMapped: false });
  ledMesh = new THREE.InstancedMesh(geo, mat, ledCount);
  placeLeds();
  data.leds.forEach((l, i) => ledMesh.setColorAt(i, new THREE.Color(OFF, OFF, OFF)));
  world.add(ledMesh);


  const counts = data.strips.map(s => `${s.name}: ${s.count}`).join('<br>');
  $('sceneinfo').innerHTML = `<b>${sceneDir.split('/').pop()}</b> – ${ledCount} LEDs` +
    `${ledmap ? `, ledmap ${ledmap.width}x${ledmap.height}` : ''}<br><small>${counts}</small>` +
    (data.source === 'sample' ? '<p><small>Gestileerde persoon met rode labjas en hartjesbroek; ' +
      'nog geen Fusion-geometrie. COB is alleen visueel, niet gekoppeld aan WLED.</small></p>' : '');
  const model = $('help-model');
  model.querySelectorAll('p').forEach(p => p.remove());
  model.hidden = !data.notes?.length;
  for (const note of data.notes || []) {
    const paragraph = document.createElement('p');
    paragraph.textContent = note;
    model.appendChild(paragraph);
  }

  sceneZUp = (data.up || 'z') === 'z';
  applyUp();
  frameCamera();
}

function placeLeds() {
  if (!ledMesh) return;
  const m4 = new THREE.Matrix4();
  const showHidden = $('xray').checked;
  data.leds.forEach((l, i) => {
    const offset = data.strips[l.s].display_offset || [0, 0, 0];
    const q = l.d || [l.p[0] + offset[0], l.p[1] + offset[1], l.p[2] + offset[2]];
    m4.makeTranslation(q[0], q[1], q[2]);
    if (l.h && !showHidden) m4.scale(new THREE.Vector3(0, 0, 0));
    ledMesh.setMatrixAt(i, m4);
  });
  ledMesh.instanceMatrix.needsUpdate = true;
  ledMesh.computeBoundingSphere();
}

let sceneZUp = true;
function applyUp() {
  world.rotation.set(sceneZUp ? -Math.PI / 2 : 0, 0, 0);
  world.updateMatrixWorld(true);
}

// Start on what matters: the box around all LEDs (head band, shoulder strips, AED), with some room above for the
// head, sized to fit this screen. Phones in portrait get the same framing, just from further away.
const VIEW_DIR = new THREE.Vector3(0.3, 0.18, 1).normalize();
let cameraTouched = false;
controls.addEventListener('start', () => { cameraTouched = true; });

function ledBox() {
  const box = new THREE.Box3(), m = new THREE.Matrix4(), v = new THREE.Vector3();
  if (!ledMesh) return box;
  world.updateMatrixWorld(true);
  for (let i = 0; i < ledMesh.count; i++) {
    ledMesh.getMatrixAt(i, m);
    box.expandByPoint(v.setFromMatrixPosition(m).applyMatrix4(world.matrixWorld));
  }
  return box;
}

function fitTo(box) {
  const size = box.getSize(new THREE.Vector3());
  box.max.y += size.y * 0.10;                       // crown of the head above the head band
  box.min.y -= size.y * 0.08;
  const c = box.getCenter(new THREE.Vector3());
  box.getSize(size);
  const tanV = Math.tan(THREE.MathUtils.degToRad(camera.fov / 2));
  const dist = 1.3 * Math.max(size.y / 2 / tanV, Math.max(size.x, size.z) / 2 / (tanV * camera.aspect)) + size.z / 2;
  controls.target.copy(c);
  camera.position.copy(c).addScaledVector(VIEW_DIR, dist);
}

function frameCamera() {
  const all = new THREE.Box3().setFromObject(world);
  const size = all.getSize(new THREE.Vector3()).length();
  camera.near = size / 100; camera.far = size * 20;
  const leds = ledBox();
  if (params.has('full') || leds.isEmpty()) {
    controls.target.copy(all.getCenter(new THREE.Vector3()));
    camera.position.copy(controls.target).add(new THREE.Vector3(0.35, 0.25, 1).normalize().multiplyScalar(size * 1.4));
  } else {
    fitTo(leds);
  }
  // ?focus=x,y,z,dist[,dx,dy,dz]  (scene mm, optional view direction) – fixed close-up, e.g. for screenshots
  const focus = (params.get('focus') || '').split(',').map(Number);
  if (focus.length >= 4 && focus.every(Number.isFinite)) {
    world.updateMatrixWorld(true);
    const t = world.localToWorld(new THREE.Vector3(focus[0], focus[1], focus[2]));
    const dir = focus.length >= 7
      ? new THREE.Vector3(focus[4], focus[5], focus[6]).transformDirection(world.matrixWorld)
      : new THREE.Vector3(0.35, 0.25, 1);
    controls.target.copy(t);
    camera.position.copy(t).add(dir.normalize().multiplyScalar(focus[3]));
  }
  camera.updateProjectionMatrix();
}
// Turning a phone or resizing the window re-fits the start view, until someone moves the camera themselves.
addEventListener('resize', () => { if (ledMesh && !cameraTouched) frameCamera(); });

// ------------------------------------------------------------------ WLED connection
let ws = null, liveWs = null, wantConnected = false, reconnectTimer = null;
let wledInfo = null, liveWarning = '', lastFrame = -Infinity, lastLiveRequest = 0;

function setStatus(text, cls = '') {
  const el = $('status');
  el.textContent = text;
  el.className = cls;
}

function connect() {
  const host = $('ip').value.trim();
  if (!host) return;
  localStorage.setItem('drlove.wled', host);
  wantConnected = true;
  $('connect').textContent = 'Stop';
  openSocket(host);
}

function disconnect() {
  wantConnected = false;
  clearTimeout(reconnectTimer);
  if (ws) ws.close();
  ws = null;
  closeLiveSocket();
  $('connect').textContent = 'Verbind';
  setStatus('niet verbonden – demo-animatie');
}

function closeLiveSocket() {
  liveWs?.close();
  liveWs = null;
}

function openSocket(host) {
  if (ws) ws.close();
  closeLiveSocket();
  wledInfo = null;
  liveWarning = '';
  lastFrame = -Infinity;
  lastLiveRequest = performance.now();
  setStatus(`verbinden met ${host}…`);
  // https pages (Dr Love host behind Cloudflare) can only open wss://
  const socket = ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${host}/ws`);
  socket.binaryType = 'arraybuffer';
  socket.onmessage = ({ data }) => {
    if (socket !== ws) return;
    if (typeof data === 'string') onText(data);
    else onLive(new Uint8Array(data));
  };
  socket.onclose = () => {
    if (socket === ws) setAdmin(false);
    if (socket !== ws || !wantConnected) return;
    closeLiveSocket();
    setStatus(`verbinding met ${host} verbroken, opnieuw proberen…`, 'err');
    reconnectTimer = setTimeout(() => wantConnected && openSocket(host), 2000);
  };
  socket.onerror = () => {
    if (socket === ws) setStatus(`kan ${host} niet bereiken`, 'err');
  };
}

function requestLive() {
  lastLiveRequest = performance.now();
  if (!wledInfo) {
    ws.send('{"v":true}');
  } else if (wledInfo.drloveLive) {
    closeLiveSocket();
    const stream = liveWs = new WebSocket(new URL('/drlove/live', ws.url));
    stream.binaryType = 'arraybuffer';
    stream.onmessage = ({ data }) => {
      if (stream === liveWs && data instanceof ArrayBuffer) onLive(new Uint8Array(data));
    };
    stream.onerror = () => {
      if (stream === liveWs) reportLiveStatus('volledige livefeed niet bereikbaar');
    };
  } else {
    ws.send('{"lv":true}');
  }
}

function reportLiveStatus(warning = liveWarning) {
  liveWarning = warning;
  const { name, ver, leds } = wledInfo;
  if (leds.count !== ledCount) warning = `LET OP: WLED heeft ${leds.count} LEDs, scene ${ledCount}`;
  setStatus(`verbonden: ${name} (WLED ${ver})${warning ? ` – ${warning}` : ''}`, warning ? 'err' : 'ok');
}

function onText(txt) {
  let j;
  try { j = JSON.parse(txt); } catch { return; }
  if (j.hostNotice) setAedStatus(j.hostNotice, 'err');
  if (j.hostPanel) setAdmin(true);
  if (j.state) { updateAedState(j.state); updateAdmin(j.state); }
  if (j.info?.leds) {
    const first = !wledInfo;
    wledInfo = j.info;
    reportLiveStatus();
    if (first) requestLive();
  }
}

// Dr Love streams v1 in physical order. Stock WLED sends v2 for the matrix grid only.
function onLive(buf) {
  if (buf[0] !== 0x4c || !wledInfo) return;
  let warning = '';
  if (buf[1] === 1) {
    if (buf.length < 5 || (buf.length - 2) % 3 !== 0) {
      reportLiveStatus('ongeldig liveframe');
      return;
    }
    const bytes = Math.min(ledColors.length, buf.length - 2);
    for (let i = 0; i < bytes; i++) ledColors[i] = buf[2 + i] / 255;
    ledColors.fill(0, bytes);
  } else if (buf[1] === 2) {
    const w = buf[2], h = buf[3];
    if (!ledmap || ledmap.width !== w || ledmap.height !== h) {
      reportLiveStatus(`WLED stuurt 2D ${w}x${h}, maar ledmap.json past niet – genereer de ledmap opnieuw`);
      return;
    }
    if (buf.length !== 4 + w * h * 3) {
      reportLiveStatus('ongeldig matrixframe');
      return;
    }
    if (ledmap.map.length > w * h) {
      ledColors.fill(0);
      warning = 'alleen livebeeld van de matrix; geen livekleuren voor de strips';
    }
    for (let c = 0; c < w * h; c++) {
      const led = ledmap.map[c];
      if (led < 0 || led >= ledCount) continue;
      for (let k = 0; k < 3; k++) ledColors[led * 3 + k] = buf[4 + c * 3 + k] / 255;
    }
  } else {
    return;
  }
  lastFrame = performance.now();
  if (warning !== liveWarning) reportLiveStatus(warning);
}

function wsOpen() { return ws && ws.readyState === WebSocket.OPEN; }

function pressWled(id, act = 'short') {
  if (wsOpen()) ws.send(JSON.stringify({ DrLove: { btn: id, act } }));
  else demoPulse = performance.now();
}

// The arcade buttons drive the games, which time presses themselves: send the raw level.
function holdWled(id, down) {
  if (wsOpen()) ws.send(JSON.stringify({ DrLove: { btn: id, down } }));
  else if (down) demoPulse = performance.now();
}

const sameAction = (x, y) => JSON.stringify(x) === JSON.stringify(y);

// Show a control as pressed in 3D: pushed 2 mm into its housing and lit, whether pressed by mouse, key or panel.
function showPressed(action, on) {
  controlMeshes.filter(m => sameAction(m.userData.control.action, action)).forEach(m => {
    const push = m.userData.control.push || [0, 0, 0];
    m.position.set(...push.map(v => (on ? 2 * v : 0)));
    m.material.emissive.setHex(on ? 0x666666 : 0x000000);
  });
}

// ------------------------------------------------------------------ non-WLED lights (COB strobe)
function setupLights() {
  lamps = (data.lights || []).map((l, idx) => {
    const parts = lightParts.filter(p => p.light === idx);
    const lampsOf = parts.flatMap(p => lampPoints(p.mesh.geometry).map(pos => {
      // inverse-square falloff (mm): bright spill right next to the strip, little on the rest of the body
      const lamp = new THREE.PointLight(new THREE.Color(...l.color), 0, 160, 2);
      lamp.position.copy(pos);
      world.add(lamp);
      return lamp;
    }));
    return { ...l, parts, lamps: lampsOf };
  });
}

// Spread lamps along a strip (farthest-point sampling) so long COB runs light their whole surroundings.
function lampPoints(geo) {
  const pos = geo.attributes.position;
  const pts = Array.from({ length: pos.count }, (_, i) => new THREE.Vector3().fromBufferAttribute(pos, i));
  geo.computeBoundingBox();
  const size = geo.boundingBox.getSize(new THREE.Vector3());
  const n = Math.min(12, Math.max(1, Math.round(Math.max(size.x, size.y, size.z) / 30)));
  const chosen = [geo.boundingBox.getCenter(new THREE.Vector3())];
  if (n > 1) {
    chosen.length = 0;
    chosen.push(pts[0]);
    while (chosen.length < n) {
      let best = null, bestD = -1;
      for (const p of pts) {
        const d = Math.min(...chosen.map(c => c.distanceToSquared(p)));
        if (d > bestD) { bestD = d; best = p; }
      }
      chosen.push(best);
    }
  }
  return chosen;
}

function holdLight(idx, on) {
  if (on === heldLights.has(idx)) return;
  if (on) heldLights.add(idx); else heldLights.delete(idx);
  // The real strobe drives FLASH_SYNC (GPIO39) high while it flashes; mirror that into the ladder usermod.
  if (data.lights?.[idx]?.mode === 'strobe') {
    aed.strobeBtn?.classList.toggle('held', on);
    if (wsOpen()) ws.send(JSON.stringify({ DrLoveLadder: { sim: { flash: on ? 1 : 0 } } }));
  }
  triggerMeshes.filter(m => m.userData.trigger === idx).forEach(m => {
    m.position.set(0, 0, on ? -2 : 0);
    m.material.emissive.setHex(on ? 0x666666 : 0x000000);
  });
}

function lightsFrame(t) {
  lamps.forEach((l, idx) => {
    // A real strobe flash is ~ms long but the eye holds it; on a 60 Hz screen a 25 ms on-window can fall
    // between frames. So each flash starts at full and decays over ~30 ms (afterglow): every flash shows.
    let b = 0;
    if (steadyLights.has(idx)) b = 1;
    else if (heldLights.has(idx)) {
      if (l.mode !== 'strobe') b = 1;
      else {
        if (l.heldSince === undefined) l.heldSince = t;
        const since = ((t - l.heldSince) * l.hz / 1000 % 1) * 1000 / l.hz;   // ms since this flash
        b = Math.exp(-since / 30);
      }
    }
    if (!heldLights.has(idx)) l.heldSince = undefined;
    const on = b > 0.02;
    l.lamps.forEach(lamp => { lamp.intensity = 1500 * b; });
    l.parts.forEach(p => {
      p.mat.emissive.setRGB(...(on ? l.color : [0, 0, 0]));
      p.mat.emissiveIntensity = 4 * b;
    });
    glowParts.filter(g => g.light === idx).forEach(g => {
      g.mat.visible = on;
      g.mat.uniforms.color.value.setRGB(...l.color.map(c => c * b));
    });
  });
}

// Light shining through white PLA: additive overlay on the cover. The strip shines perpendicular
// outward (per-point `dirs`); the wall surface in front of it turns evenly bright white.
function addGlow(mesh, glow) {
  const pad = (a) => { const v = a.map(p => new THREE.Vector3(...p)); while (v.length < 128) v.push(v[v.length - 1]); return v.slice(0, 128); };
  const mat = new THREE.ShaderMaterial({
    uniforms: {
      pts: { value: pad(glow.points) }, dirs: { value: pad(glow.dirs) },
      width: { value: glow.width ?? 4 }, spread: { value: glow.spread }, depth: { value: glow.depth ?? 25 },
      ambient: { value: glow.ambient }, color: { value: new THREE.Color(1, 1, 1) }, strength: { value: 3.0 },
    },
    vertexShader: `varying vec3 vPos;
      void main() { vPos = position; gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0); }`,
    fragmentShader: `uniform vec3 pts[128]; uniform vec3 dirs[128]; uniform float width; uniform float spread;
      uniform float depth; uniform float ambient; uniform vec3 color; uniform float strength;
      varying vec3 vPos;
      void main() {
        float best = 0.0;
        for (int i = 0; i < 128; i++) {
          vec3 v = vPos - pts[i];
          float along = dot(v, dirs[i]);
          if (along < -2.0 || along > depth) continue;
          float lateral = length(v - along * dirs[i]);
          best = max(best, 1.0 - smoothstep(width, width + spread, lateral));
        }
        gl_FragColor = vec4(color * (ambient + strength * best), 1.0);
      }`,
    transparent: true, blending: THREE.AdditiveBlending, depthWrite: false, side: THREE.DoubleSide,
    polygonOffset: true, polygonOffsetFactor: -1, polygonOffsetUnits: -1,
  });
  mat.visible = false;
  const overlay = new THREE.Mesh(mesh.geometry, mat);
  overlay.renderOrder = 2;
  mesh.add(overlay);
  return mat;
}

// ------------------------------------------------------------------ demo animation (no WLED)
let demoPulse = 0;
function demoFrame(t) {
  const c = new THREE.Color();
  const pulse = Math.max(0, 1 - (t - demoPulse) / 400);
  data.strips.forEach((s, si) => {
    for (let k = 0; k < s.count; k++) {
      c.setHSL((k / s.count + t / 4000 + si * 0.15) % 1, 1, 0.5);
      c.lerp(new THREE.Color(1, 1, 1), pulse);
      const i = (s.start + k) * 3;
      ledColors[i] = c.r; ledColors[i + 1] = c.g; ledColors[i + 2] = c.b;
    }
  });
}

// ------------------------------------------------------------------ interaction
const ray = new THREE.Raycaster();
const mouse = new THREE.Vector2();
function pick(ev, objects) {
  const rect = renderer.domElement.getBoundingClientRect();
  mouse.set(((ev.clientX - rect.left) / rect.width) * 2 - 1, -((ev.clientY - rect.top) / rect.height) * 2 + 1);
  ray.setFromCamera(mouse, camera);
  return ray.intersectObjects(objects, false)[0];
}

// Pressing a CAD button holds it until the pointer is released, like the real thing.
let heldTrigger = null, heldControl = null;
renderer.domElement.addEventListener('pointerdown', (ev) => {
  const hit = pick(ev, [...triggerMeshes, ...controlMeshes]);
  if (!hit) return;
  ev.preventDefault();
  renderer.domElement.setPointerCapture(ev.pointerId);
  controls.enabled = false;
  const u = hit.object.userData;
  if (u.trigger !== undefined) { heldTrigger = u.trigger; holdLight(heldTrigger, true); return; }
  heldControl = u.control;
  controlEdge(heldControl.action, true);
}, true);
function releasePointerControl() {
  if (heldTrigger !== null) holdLight(heldTrigger, false);
  if (heldControl) controlEdge(heldControl.action, false);
  if (heldTrigger !== null || heldControl) controls.enabled = true;
  heldTrigger = null;
  heldControl = null;
}
addEventListener('pointerup', releasePointerControl);
addEventListener('pointercancel', releasePointerControl);
renderer.domElement.addEventListener('dblclick', (ev) => {
  // A double press on a modeled control is an input, not a camera-focus gesture.
  if (pick(ev, [...triggerMeshes, ...controlMeshes])) {
    ev.preventDefault();
    return;
  }
  const hit = pick(ev, world.children.filter(o => o.isMesh));
  if (!hit) return;
  camera.position.add(hit.point.clone().sub(controls.target));
  controls.target.copy(hit.point);
});
renderer.domElement.addEventListener('pointermove', (ev) => {
  const tip = $('hover');
  if (!ledMesh) return;
  const hit = pick(ev, [ledMesh, ...controlMeshes, ...triggerMeshes]);
  if (!hit) { tip.style.display = 'none'; return; }
  let text;
  if (hit.object === ledMesh) {
    const i = hit.instanceId, s = data.strips[data.leds[i].s];
    const rgb = [0, 1, 2].map(k => Math.round(ledColors[i * 3 + k] * 255)).join(',');
    text = `LED ${i} · ${s.name} #${i - s.start} · rgb(${rgb})`;
  } else if (hit.object.userData.trigger !== undefined) {
    const l = data.lights[hit.object.userData.trigger];
    text = `${l.label} – ingedrukt houden = ${l.name.replace(/_/g, ' ')} (los van WLED)`;
  } else {
    const c = hit.object.userData.control;
    const how = c.action.power ? 'klik = aan/uit' : 'ingedrukt houden; kort / lang (≥0,6 s) / 2x';
    text = `${c.label} – ${how}`;
  }
  tip.textContent = text;
  tip.style.display = 'block';
  tip.style.left = `${ev.clientX + 12}px`;
  tip.style.top = `${ev.clientY + 12}px`;
});

$('connect').onclick = () => (wantConnected ? disconnect() : connect());
$('ip').addEventListener('keydown', (e) => e.key === 'Enter' && !wantConnected && connect());
$('xray').onchange = (e) => {
  partMaterials.forEach(m => {
    const base = m.userData.baseOpacity ?? 1;
    const opacity = e.target.checked ? Math.min(0.25, base) : base;
    m.transparent = opacity < 1; m.opacity = opacity; m.depthWrite = opacity >= 1;
  });
  placeLeds();
};

// ------------------------------------------------------------------ menu: hide / compact / sections, remembered in localStorage
const UI_KEY = 'drlove.ui';
const ui = (() => { try { return JSON.parse(localStorage.getItem(UI_KEY)) || {}; } catch { return {}; } })();
ui.open ??= {}; ui.checks ??= {};
// Phones start with the menu folded away; once someone chooses, that choice is remembered.
ui.adminHidden ??= ui.hidden ??= matchMedia('(max-width: 700px), (pointer: coarse) and (max-width: 1024px)').matches;
const saveUi = () => localStorage.setItem(UI_KEY, JSON.stringify(ui));

function applyPanel() {
  $('panel').classList.toggle('hidden', !!ui.hidden);
  $('showpanel').classList.toggle('visible', !!ui.hidden);
  $('panel').classList.toggle('compact', !!ui.compact);
  $('compact').textContent = ui.compact ? '▸' : '▾';
  $('compact').title = ui.compact ? 'Alle opties tonen' : 'Alleen AED-bediening tonen';
  $('adminpanel').classList.toggle('hidden', !adminOn || !!ui.adminHidden);
  $('showadmin').classList.toggle('visible', adminOn && !!ui.adminHidden);
  resizeViewer();
}
let adminOn = false;
function toggleAdmin() { ui.adminHidden = !ui.adminHidden; saveUi(); applyPanel(); }
$('hideadmin').onclick = toggleAdmin;
$('showadmin').onclick = toggleAdmin;
function togglePanel() { ui.hidden = !ui.hidden; saveUi(); applyPanel(); }
$('hidepanel').onclick = togglePanel;
$('showpanel').onclick = togglePanel;
$('compact').onclick = () => { ui.compact = !ui.compact; saveUi(); applyPanel(); };
document.querySelectorAll('#panel > details, #adm-mapsec').forEach(d => {
  if (d.id in ui.open) d.open = ui.open[d.id];
  d.addEventListener('toggle', () => { ui.open[d.id] = d.open; saveUi(); });
});
for (const id of ['demo', 'xray', 'bloom']) {
  if (id in ui.checks) $(id).checked = ui.checks[id];
  $(id).addEventListener('change', () => { ui.checks[id] = $(id).checked; saveUi(); });
}
applyPanel();

// ------------------------------------------------------------------ main loop
const tmp = new THREE.Color();
const HDR = 2.5;
function animate(t) {
  requestAnimationFrame(animate);
  if (ledMesh) {
    const live = ws && ws.readyState === WebSocket.OPEN && t - lastFrame < 3000;
    if (ws && ws.readyState === WebSocket.OPEN && !live && t - lastLiveRequest > 3000) requestLive();
    if (!live && $('demo').checked) demoFrame(t);
    for (let i = 0; i < ledCount; i++) {
      // LEDs render above 1.0 so only they pass the bloom threshold, not the lit parts
      tmp.setRGB(Math.max(OFF, ledColors[i * 3] * HDR), Math.max(OFF, ledColors[i * 3 + 1] * HDR), Math.max(OFF, ledColors[i * 3 + 2] * HDR));
      ledMesh.setColorAt(i, tmp);
    }
    ledMesh.instanceColor.needsUpdate = true;
    lightsFrame(t);
  }
  controls.update();
  bloom.enabled = $('bloom').checked;
  composer.render();
}

// ?wled=self: the page is served by the Dr Love host, which relays to the costume
const wledParam = params.get('wled') === 'self' ? location.host : params.get('wled');
const savedHost = wledParam || localStorage.getItem('drlove.wled');
$('ip').value = savedHost || 'drlove.local';
loadScene()
  .then(() => {
    if ($('xray').checked) $('xray').dispatchEvent(new Event('change'));
    if (wledParam) connect();
  })
  .catch((e) => { $('sceneinfo').innerHTML = `<span style="color:#f77">Scene laden mislukt: ${e.message}</span>`; });
requestAnimationFrame(animate);

// ------------------------------------------------------------------ AED controls (ladder pads, WLED buttons, power, strobe)
// Ladder pads go to the drlove_ladder usermod as a held voltage level, so the firmware's own debounce and
// short/long/double detection run exactly as with the real pads. WLED buttons 1..4 are detected here
// (same 600 ms / 350 ms timing as WLED) and sent as one virtual press.
const LADDER_KEYS = [
  { ch: 0, btn: 1, key: 'q', label: 'S&lt; <small>sternum, bij lichaam</small>' },
  { ch: 0, btn: 2, key: 'w', label: 'S&gt; <small>sternum, van lichaam</small>' },
  { ch: 1, btn: 1, key: 'a', label: 'A&lt; <small>apex, bij lichaam</small>' },
  { ch: 1, btn: 2, key: 's', label: 'A&gt; <small>apex, van lichaam</small>' },
  { ch: 1, btn: 3, key: 'd', label: 'AD <small>apex duim · tap-tempo</small>' },
];
const WLED_KEYS = [
  { id: 1, key: 'z', label: 'ARC1 <small>spellen</small>', raw: true },
  { id: 2, key: 'x', label: 'ARC2 <small>spellen</small>', raw: true },
  { id: 3, key: '1', label: 'TOP1' },
  { id: 4, key: '2', label: 'TOP2' },
];
const LONG_MS = 600, DOUBLE_MS = 350;
const aed = { on: null, ladderHeld: [0, 0], ladderTimers: [], keyDown: new Map() };

function aedRow(label, key, extra) {
  const row = document.createElement('div');
  row.className = 'btnrow';
  row.innerHTML = `<span>${key ? `<kbd>${key.toUpperCase()}</kbd> ` : ''}${label}</span>`;
  extra.forEach(e => row.appendChild(e));
  $('aed').appendChild(row);
  return row;
}

function makeButton(text, title, onDown, onUp) {
  const b = document.createElement('button');
  b.textContent = text;
  b.title = title;
  if (onUp) {
    b.onpointerdown = (e) => { b.setPointerCapture(e.pointerId); onDown(); };
    b.onpointerup = b.onpointercancel = () => onUp();
  } else b.onclick = onDown;
  return b;
}

function ladderSend(ch, btn) {
  if (!wsOpen()) { setAedStatus('niet verbonden – ladder werkt alleen met WLED', 'err'); return; }
  ws.send(JSON.stringify({ DrLoveLadder: { sim: { ch, btn } } }));
}

function ladderHold(l, on) {
  const cur = aed.ladderHeld[l.ch];
  if (on) aed.ladderHeld[l.ch] = l.btn;
  else if (cur === l.btn) aed.ladderHeld[l.ch] = 0;
  else return;
  if (aed.ladderHeld[l.ch] !== cur) ladderSend(l.ch, aed.ladderHeld[l.ch]);
  LADDER_KEYS.filter(x => x.ch === l.ch).forEach(x => showPressed({ ladder: [x.ch, x.btn] }, aed.ladderHeld[l.ch] === x.btn));
  l.holdBtn?.classList.toggle('held', aed.ladderHeld[l.ch] === l.btn);
}

// Scripted press patterns: [hold, release, hold, ...] in ms.
function ladderScript(l, pattern) {
  aed.ladderTimers.forEach(clearTimeout);
  aed.ladderTimers = [];
  let t = 0;
  pattern.forEach((ms, i) => {
    const on = i % 2 === 0;
    aed.ladderTimers.push(setTimeout(() => ladderHold(l, on), t));
    t += ms;
  });
  aed.ladderTimers.push(setTimeout(() => ladderHold(l, false), t));
}

// WLED-like press detection for a held key/pointer.
function wledDown(w) {
  w.downAt = performance.now();
  w.longSent = false;
  w.holdBtn?.classList.add('held');
  showPressed({ wled: w.id }, true);
  clearTimeout(w.longTimer);
  if (w.raw) { holdWled(w.id, true); return; }
  w.longTimer = setTimeout(() => { w.longSent = true; w.pending = false; clearTimeout(w.doubleTimer); pressWled(w.id, 'long'); }, LONG_MS);
}

function wledUp(w) {
  if (w.downAt === undefined) return;
  w.downAt = undefined;
  w.holdBtn?.classList.remove('held');
  showPressed({ wled: w.id }, false);
  clearTimeout(w.longTimer);
  if (w.raw) { holdWled(w.id, false); return; }
  if (w.longSent) return;
  if (w.pending) {
    w.pending = false;
    clearTimeout(w.doubleTimer);
    pressWled(w.id, 'double');
    return;
  }
  w.pending = true;
  w.doubleTimer = setTimeout(() => { w.pending = false; pressWled(w.id, 'short'); }, DOUBLE_MS);
}

function togglePower() {
  showPressed({ power: true }, true);
  setTimeout(() => showPressed({ power: true }, false), 180);
  if (!wsOpen()) { setAedStatus('niet verbonden', 'err'); return; }
  ws.send(JSON.stringify({ on: !(aed.on ?? true) }));
}

function strobeIndex() {
  const i = (data.lights || []).findIndex(l => l.mode === 'strobe');
  return i;
}

function setupAed() {
  const si = strobeIndex();
  for (const l of LADDER_KEYS) {
    if (l.ch === 1 && si >= 0 && !aed.strobeBtn) addStrobeRow(si);
    l.holdBtn = makeButton('houd', 'Ingedrukt houden = knop op de ladder', () => ladderHold(l, true), () => ladderHold(l, false));
    aedRow(l.label, l.key, [
      l.holdBtn,
      makeButton('kort', 'kort drukken (120 ms)', () => ladderScript(l, [120])),
      makeButton('lang', 'lang drukken (900 ms)', () => ladderScript(l, [900])),
      makeButton('2x', 'dubbel drukken', () => ladderScript(l, [100, 120, 100])),
    ]);
  }
  for (const w of WLED_KEYS) {
    w.holdBtn = makeButton('houd', w.raw ? 'Ingedrukt houden. Lang ARC1 = spelmenu, kort = volgende, lang = kies'
      : 'Ingedrukt houden: kort / lang (≥600 ms) / 2x binnen 350 ms', () => wledDown(w), () => wledUp(w));
    aedRow(`${w.label} <small>#${w.id}</small>`, w.key, [w.holdBtn]);
  }
  aed.powerBtn = makeButton('aan/uit', 'PWR_SW (WLED-knop 0, schakelaar)', togglePower);
  aedRow('PWR_SW <small>#0</small>', 'p', [aed.powerBtn]);
}

function addStrobeRow(si) {
  aed.strobeBtn = makeButton('flits', 'Ingedrukt houden = COB-stroboscoop + FLASH_SYNC', () => holdLight(si, true), () => holdLight(si, false));
  const test = makeButton('aan', 'Test: COB continu aan, zonder stroboscoop en zonder FLASH_SYNC', () => {
    const on = !steadyLights.has(si);
    if (on) steadyLights.add(si); else steadyLights.delete(si);
    test.textContent = on ? 'uit' : 'aan';
  });
  aedRow('SD <small>sternum duim · strobo</small>', 'e', [aed.strobeBtn, test]);
}

function setAedStatus(html, cls = '') {
  const el = $('aedstatus');
  el.innerHTML = html;
  el.style.color = cls === 'err' ? '#f77' : cls === 'ok' ? '#6f6' : '';
}

function updateAedState(st) {
  if (typeof st.on === 'boolean') aed.on = st.on;
  if (aed.powerBtn) aed.powerBtn.textContent = aed.on === false ? 'uit → aan' : 'aan → uit';
  const lad = st.DrLoveLadder, core = st.DrLove?.last, tempo = st.DrLove, game = st.DrLove?.game;
  const parts = [`WLED ${aed.on === false ? '<b style="color:#f77">UIT</b>' : 'aan'}${st.ps > 0 ? `, preset ${st.ps}` : ''}`];
  if (lad) {
    const pad = ['STERNUM', 'APEX'];
    if (lad.last?.n > 0) {
      const a = lad.last;
      parts.push(`ladder: ${esc(a.name ?? `${a.pad} K${a.btn}`)} ${a.act} → ${a.ignored ? 'genegeerd (uit)' : a.tap ? (a.act === 'long' ? 'tempo reset' : 'tempo tik') : a.ps ? `preset ${a.ps}` : 'geen preset'}`);
    }
    (lad.fault || []).forEach((f, i) => f && parts.push(`<span style="color:#f77">STORING ${pad[i]}</span>`));
    if (lad.flash) parts.push('<span style="color:#fc6">flitssync actief</span>');
  }
  if (tempo?.bpm) parts.push(`tempo ${tempo.bpm} BPM${tempo.tap ? ' <b style="color:#ff4f8b">getikt</b>' : ''}${tempo.pulse ? ' · beat-puls' : ''}`);
  if (game && game.st && game.st !== 'idle') {
    const res = game.st !== 'result' ? '' : ` · ${esc(game.answer ?? game.wheel ?? game.score)}`;
    parts.push(`<span style="color:#6cf">spel: ${esc(game.name)}${res}</span>${game.hint ? `<br><b style="color:#fff">${esc(game.hint)}</b>` : ''}`);
  }
  if (core) parts.push(`knop #${core.btn} ${core.act}${core.ok ? '' : ' – <span style="color:#f77">niet geconfigureerd op dit bord</span>'}`);
  setAedStatus(parts.join('<br>'));
}

// ------------------------------------------------------------------ Beheer panel: only via the Dr Love host, which checks every message.
// Live changes go over the websocket; saving/deleting presets and the button mapping are POSTs (the host backs up first).
let adminMeta = null, lastAdminState = null, segSig = '', shownPs = 0;
const ADM = id => $(`adm-${id}`);
const hex = c => '#' + (c || [0, 0, 0]).map(v => v.toString(16).padStart(2, '0')).join('');
const rgb = h => [1, 3, 5].map(i => parseInt(h.slice(i, i + 2), 16));
const esc = s => String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const SET_COLORS = ['#666', '#c62828', '#2e7d32', '#1565c0', '#ef6c00', '#6a1b9a', '#00838f', '#827717'];
const SLIDERS = [['sx', 'Snelheid'], ['ix', 'Intensiteit'], ['c1', 'Extra 1'], ['c2', 'Extra 2'], ['c3', 'Extra 3']];
const COLOR_LABELS = ['Fx', 'Bg', 'Cs'];
const MAP_ROWS = [['sternum', 1, 'S<'], ['sternum', 2, 'S>'], ['apex', 1, 'A<'], ['apex', 2, 'A>'], ['apex', 3, 'AD']];
// K1 sits closest to the body, the last one under the thumb
const isTap = (pad, btn) => adminMeta?.map?.tap?.pad === pad && adminMeta.map.tap.btn === btn;

function fillSelect(sel, items, first) {
  const v = sel.value;
  sel.length = 0;
  if (first) sel.add(new Option(first, ''));
  for (const { id, n } of items) sel.add(new Option(n, id));
  sel.value = v;
}
// WLED's fxdata flags: 2 = made for a matrix (2D), 1 or none = strip (1D), 0 = single pixel.
function fxDims(fx) {
  const f = (adminMeta?.fxdata?.[fx] ?? '').split(';')[3] ?? '';
  const d2 = f.includes('2');
  return { d2, d1: f.includes('1') || !d2 };
}
const MATRIX_MARK = ' ▦';
function fillFx(items) {
  const sel = ADM('fx'), v = sel.value;
  sel.length = 0;
  sel.textContent = '';
  if (!adminMeta?.fxdata?.length) {
    for (const { id, n } of items) sel.add(new Option(n, id));
  } else {
    for (const [label, want] of [['Matrix-effecten ▦ (2D)', true], ['Strip-effecten (1D)', false]]) {
      const g = document.createElement('optgroup');
      g.label = label;
      for (const { id, n } of items) if (fxDims(id).d2 === want) g.append(new Option(want ? n + MATRIX_MARK : n, id));
      sel.append(g);
    }
  }
  sel.value = v;
}
const isMatrix = s => (s.stopY ?? 1) - (s.startY ?? 0) > 1;
function showFxDims(fx, segs) {
  if (!adminMeta?.fxdata?.length) { ADM('fxdim').textContent = ''; return; }
  const d = fxDims(fx);
  const strips = segs.some(s => !isMatrix(s));
  ADM('fxdim').textContent = d.d2
    ? `▦ matrix-effect${!d.d1 && strips ? ' · alleen zinvol op de Matrix' : ''}`
    : `strip-effect${segs.some(isMatrix) ? ' · op de Matrix uitgerekt' : ''}`;
}
const presetItems = () => (adminMeta?.presets || []).map(p => ({ id: p.id, n: `${p.id} · ${p.n}` }));
const presetName = id => adminMeta?.presets.find(p => p.id === id)?.n;

async function loadMeta(fresh) {
  try {
    const r = await fetch('/drlove/meta' + (fresh ? '?fresh' : ''), { cache: 'no-store' });
    if (!r.ok) throw new Error(r.status);
    applyMeta(await r.json());
  } catch {
    if (!adminMeta) applyMeta({ effects: [], palettes: [], fxdata: [], presets: [], map: null });
  }
}

function applyMeta(m) {
  adminMeta = m;
  const named = list => (list || []).map((n, id) => ({ id, n })).filter(x => x.n && x.n !== 'RSVD' && x.n !== '-')
    .map(x => ({ id: x.id, n: x.n.split('@')[0] })).sort((a, b) => (a.id === 0 ? -1 : b.id === 0 ? 1 : a.n.localeCompare(b.n)));
  fillFx(named(m.effects));
  fillSelect(ADM('pal'), named(m.palettes));
  showPal();
  fillSelect(ADM('ps'), presetItems(), '–');
  renderMap();
  showPulse();
  if (lastAdminState) updateAdmin(lastAdminState);
}

async function setAdmin(on) {
  adminOn = !!on; applyPanel();
  if (on && !palx) loadPalx();
  if (on && !adminMeta) await loadMeta();
}

// While someone drags or types, incoming state must not move the control under their finger.
const busy = el => document.activeElement === el || performance.now() - (el._t || 0) < 1500;
$('sec-admin').addEventListener('input', e => { e.target._t = performance.now(); });
const setVal = (el, v) => { if (v !== undefined && !busy(el)) el.value = v; };
const setChk = (el, v) => { if (v !== undefined && !busy(el)) el.checked = !!v; };

// The segment whose look the effect controls show: the first selected one (WLED applies changes to all selected).
function focusSeg(st) {
  const segs = st.seg || [];
  return segs.find(s => s.sel) || segs.find(s => s.id === st.mainseg) || segs[0];
}

function updateAdmin(st) {
  lastAdminState = st;
  if (!adminOn) return;
  if (!busy(ADM('ps'))) ADM('ps').value = st.ps > 0 && presetName(st.ps) ? String(st.ps) : '';
  if (st.ps !== shownPs && st.ps > 0 && presetName(st.ps) && !busy(ADM('pname')) && !busy(ADM('pid'))) {
    ADM('pname').value = presetName(st.ps); ADM('pid').value = st.ps;
    showPulse();
  }
  if (adminMeta) shownPs = st.ps;
  setChk(ADM('on'), st.on);
  setVal(ADM('bri'), st.bri);
  setVal(ADM('tt'), st.transition);
  ADM('ttv').textContent = `${(+ADM('tt').value / 10).toFixed(1)} s`;
  renderSegs(st.seg || []);
  const seg = focusSeg(st);
  if (!seg) return;
  const sel = (st.seg || []).filter(s => s.sel);
  ADM('fxfor').textContent = sel.length > 1 ? `(${sel.length} segmenten)` : `(${seg.n || `segment ${seg.id}`})`;
  setVal(ADM('fx'), seg.fx);
  showFxDims(seg.fx, sel.length ? sel : [seg]);
  setVal(ADM('pal'), seg.pal);
  renderFxControls(seg);
  setChk(ADM('rev'), seg.rev);
  setChk(ADM('mi'), seg.mi);
}

// ---- segments grouped by WLED "set", like the badges in the WLED app
function renderSegs(segs) {
  const sig = JSON.stringify(segs.map(s => [s.id, s.n, s.set]));
  const box = ADM('segs');
  if (sig !== segSig) {
    segSig = sig;
    const groups = new Map();
    for (const s of segs) {
      const k = s.set || 0;
      if (!groups.has(k)) groups.set(k, []);
      groups.get(k).push(s);
    }
    box.innerHTML = [...groups.keys()].sort((a, b) => a - b).map(k => {
      const badge = `<span class="setb" style="background:${SET_COLORS[k % SET_COLORS.length]}">${k + 1}</span>`;
      const rows = groups.get(k).map(s => `<div class="segrow" data-id="${s.id}">
        <input type="checkbox" class="seg-sel" title="selecteren"><span>${esc(s.n || `Segment ${s.id}`)}</span>
        <select class="seg-set" title="groep">${[0, 1, 2, 3].map(g => `<option value="${g}"${g === (s.set || 0) ? ' selected' : ''}>${g + 1}</option>`).join('')}</select>
        <input type="checkbox" class="seg-on" title="aan/uit"><input type="range" class="seg-bri" min="0" max="255" title="helderheid"></div>`).join('');
      return `<div class="seggrp" data-set="${k}"><label><input type="checkbox" class="grp-sel" title="hele groep selecteren">${badge} Groep ${k + 1}</label>${rows}</div>`;
    }).join('');
  }
  for (const s of segs) {
    const row = box.querySelector(`.segrow[data-id="${s.id}"]`);
    if (!row) continue;
    setChk(row.querySelector('.seg-sel'), s.sel);
    setChk(row.querySelector('.seg-on'), s.on);
    setVal(row.querySelector('.seg-bri'), s.bri);
  }
  for (const g of box.querySelectorAll('.seggrp')) {
    const sels = [...g.querySelectorAll('.seg-sel')].map(c => c.checked);
    const gc = g.querySelector('.grp-sel');
    gc.checked = sels.every(Boolean);
    gc.indeterminate = !gc.checked && sels.some(Boolean);
  }
}

ADM('segs').addEventListener('change', (e) => {
  const t = e.target, row = t.closest('.segrow');
  if (t.classList.contains('grp-sel')) {
    const ids = [...t.closest('.seggrp').querySelectorAll('.segrow')].map(r => +r.dataset.id);
    adminSend({ seg: ids.map(id => ({ id, sel: t.checked })) });
  } else if (row && t.classList.contains('seg-sel')) adminSend({ seg: [{ id: +row.dataset.id, sel: t.checked }] });
  else if (row && t.classList.contains('seg-on')) adminSend({ seg: [{ id: +row.dataset.id, on: t.checked }] });
  else if (row && t.classList.contains('seg-set')) adminSend({ seg: [{ id: +row.dataset.id, set: +t.value }] });
});
const segBriSend = {};
ADM('segs').addEventListener('input', (e) => {
  const row = e.target.closest('.segrow');
  if (!row || !e.target.classList.contains('seg-bri')) return;
  const id = +row.dataset.id;
  (segBriSend[id] ||= throttled(() => adminSend({ seg: [{ id, bri: +row.querySelector('.seg-bri').value }] })))(false);
});
ADM('segs').addEventListener('change', (e) => {
  const row = e.target.closest('.segrow');
  if (row && e.target.classList.contains('seg-bri')) segBriSend[+row.dataset.id]?.(true);
});

// ---- effect controls for the selection, labelled the way WLED's fxdata describes the effect
function fxInfo(fx) {
  const d = adminMeta?.fxdata?.[fx] ?? '';
  const p = d === '' ? [] : d.split(';');
  const part = i => (p.length > i && p[i] !== '' ? p[i].split(',') : []);
  return { defined: d.length > 0, sl: part(0), co: part(1), pa: part(2) };
}

let fxSig = '';
function renderFxControls(seg) {
  const f = fxInfo(seg.fx);
  const sig = `${seg.fx}|${adminMeta?.fxdata?.length}|${(seg.col || []).length}`;
  if (sig !== fxSig) {
    fxSig = sig;
    ADM('sliders').innerHTML = SLIDERS.map(([k, def], i) => {
      const show = (!f.defined && i < (seg.fx < 128 ? 2 : 5)) || (f.sl[i] ?? '') !== '';
      const label = f.sl[i] && f.sl[i] !== '!' ? f.sl[i] : def;
      return show ? `<label>${esc(label)} <input type="range" data-k="${k}" min="0" max="${k === 'c3' ? 31 : 255}"></label>` : '';
    }).join('');
    ADM('opts').innerHTML = [0, 1, 2].map(i => {
      const l = f.sl[5 + i] ?? '';
      return l !== '' ? `<label><input type="checkbox" data-k="o${i + 1}"> ${esc(l === '!' ? `Optie ${i + 1}` : l)}</label>` : '';
    }).join('');
    ADM('cols').innerHTML = [0, 1, 2].map(i => {
      const l = f.co[i] ?? '';
      const show = f.defined ? l !== '' : true;
      return show ? `<button type="button" class="colbtn" data-i="${i}"><i></i>${esc(l && l !== '!' ? l : COLOR_LABELS[i])}</button>` : '';
    }).join('');
    const pa = f.pa[0] ?? '';
    const palOn = !f.defined || (pa !== '' && isNaN(pa));
    ADM('palw').style.display = palOn ? '' : 'none';
    ADM('pall').textContent = pa && pa !== '!' && isNaN(pa) ? pa.split('=')[0] : 'Palet';
  }
  for (const el of ADM('sliders').querySelectorAll('input')) setVal(el, seg[el.dataset.k]);
  for (const el of ADM('opts').querySelectorAll('input')) setChk(el, seg[el.dataset.k]);
  // a colour that is being picked in the popup is not overwritten by the (slightly older) state coming back
  for (let i = 0; i < 3; i++) if (performance.now() - colT > 1500 || popCol !== i) colVals[i] = hex((seg.col || [])[i]?.slice(0, 3));
  for (const b of ADM('cols').querySelectorAll('.colbtn')) b.querySelector('i').style.background = colVals[+b.dataset.i];
  showPal();
  if (popCol !== null) syncColorPop();
}

function adminSend(msg) { if (adminOn && wsOpen()) ws.send(JSON.stringify(msg)); }
// Sliders and colour pickers send while dragging, at most every 250 ms, plus the final value.
function throttled(fn) {
  let last = 0, timer = null;
  return (final) => {
    clearTimeout(timer);
    const wait = final ? 0 : 250 - (performance.now() - last);
    if (wait <= 0) { last = performance.now(); fn(); } else timer = setTimeout(() => { last = performance.now(); fn(); }, wait);
  };
}
function bindRange(el, msg) {
  const send = throttled(() => adminSend(msg()));
  el.addEventListener('input', () => send(false));
  el.addEventListener('change', () => send(true));
}

ADM('ps').addEventListener('change', () => {
  const id = +ADM('ps').value;
  if (!id) return;
  adminSend({ ps: id });
  ADM('pid').value = id; ADM('pname').value = presetName(id) || '';
  showPulse();
});

// ---- beat pulse: which presets flash on the beat when AD taps a tempo
function showPulse() {
  const id = +ADM('pid').value, list = adminMeta?.map?.pulse;
  ADM('pulse').disabled = !list || !(id >= 1 && id <= 250);
  ADM('pulse').checked = !!list?.includes(id);
}
ADM('pid').addEventListener('input', showPulse);
ADM('pulse').addEventListener('change', async () => {
  const ps = +ADM('pid').value, on = ADM('pulse').checked;
  msg(ADM('pmsg'), 'Opslaan…');
  try {
    applyMeta(await adminPost('/drlove/pulse', { ps, on }));
    msg(ADM('pmsg'), `Beat-puls ${on ? 'aan' : 'uit'} voor preset ${ps}`);
  } catch (e) { msg(ADM('pmsg'), `Mislukt: ${e.message}`, true); showPulse(); }
});
ADM('on').addEventListener('change', () => adminSend({ on: ADM('on').checked }));
bindRange(ADM('bri'), () => ({ bri: +ADM('bri').value }));
bindRange(ADM('tt'), () => ({ transition: +ADM('tt').value }));
ADM('tt').addEventListener('input', () => { ADM('ttv').textContent = `${(+ADM('tt').value / 10).toFixed(1)} s`; });
for (const k of ['fx', 'pal']) ADM(k).addEventListener('change', () => adminSend({ seg: { [k]: +ADM(k).value } }));
for (const k of ['rev', 'mi']) ADM(k).addEventListener('change', () => adminSend({ seg: { [k]: ADM(k).checked } }));
const sliderSend = {};
ADM('sliders').addEventListener('input', (e) => {
  const k = e.target.dataset.k;
  if (k) (sliderSend[k] ||= throttled(() => adminSend({ seg: { [k]: +ADM('sliders').querySelector(`[data-k="${k}"]`).value } })))(false);
});
ADM('sliders').addEventListener('change', (e) => sliderSend[e.target.dataset.k]?.(true));
ADM('opts').addEventListener('change', (e) => e.target.dataset.k && adminSend({ seg: { [e.target.dataset.k]: e.target.checked } }));
// Send all three colours; the slots that are not shown keep the colour the shown segment has.
const colVals = ['#000000', '#000000', '#000000'];
let colT = 0, popCol = null;
const sendCols = throttled(() => adminSend({ seg: { col: colVals.map(rgb) } }));
ADM('cols').addEventListener('click', (e) => { const b = e.target.closest('.colbtn'); if (b) openColorPop(+b.dataset.i); });

// ---- popups for palette and colours
function openPop(title, html) {
  $('poptitle').textContent = title;
  $('popbody').innerHTML = html;
  $('pop').hidden = false;
}
function closePop() { $('pop').hidden = true; popCol = null; $('popbody').innerHTML = ''; }
$('popclose').onclick = closePop;
$('pop').addEventListener('click', (e) => { if (e.target === $('pop')) closePop(); });
addEventListener('keydown', (e) => { if (e.key === 'Escape' && !$('pop').hidden) closePop(); });

// Palette colours come from WLED's /json/palx: [pos,r,g,b] stops, or "c1".."c3" (segment colours) and "r" (random).
let palx = null;
async function loadPalx() {
  try { const r = await fetch('/drlove/palx'); if (r.ok) { palx = await r.json(); showPal(); } } catch { /* names only */ }
}
const RANDOM = ['#e53935', '#fdd835', '#43a047', '#1e88e5', '#8e24aa', '#fb8c00'];
function palGradient(id) {
  const p = palx?.[id];
  if (!Array.isArray(p) || !p.length) return '#333';
  const n = p.length;
  const stops = p.map((e, i) => {
    if (Array.isArray(e)) {
      const c = e.length >= 4 ? e.slice(1, 4) : e.slice(0, 3);
      const pos = e.length >= 4 ? (e[0] / 255) * 100 : (n > 1 ? (i / (n - 1)) * 100 : 0);
      return `rgb(${c.join(',')}) ${pos.toFixed(1)}%`;
    }
    const c = e === 'r' ? RANDOM[i % RANDOM.length] : /^c[123]$/.test(e) ? colVals[+e[1] - 1] : '#333';
    return `${c} ${(n > 1 ? (i / (n - 1)) * 100 : 0).toFixed(1)}%`;
  });
  return stops.length === 1 ? stops[0].split(' ')[0] : `linear-gradient(90deg, ${stops.join(', ')})`;
}
function palItems() { return [...ADM('pal').options].map(o => ({ id: +o.value, n: o.text })); }
function showPal() {
  const id = +ADM('pal').value, b = ADM('palbtn');
  b.querySelector('i').style.background = palGradient(id);
  b.querySelector('span').textContent = ADM('pal').selectedOptions[0]?.text || '–';
}
ADM('palbtn').addEventListener('click', () => {
  const cur = +ADM('pal').value;
  openPop(ADM('pall').textContent, `<input type="text" id="palq" placeholder="zoeken" autocomplete="off"><div id="pallist">${
    palItems().map(p => `<button type="button" class="palitem${p.id === cur ? ' cur' : ''}" data-id="${p.id}">${esc(p.n)}<i class="grad" style="background:${palGradient(p.id)}"></i></button>`).join('')}</div>`);
  $('pallist').querySelector('.cur')?.scrollIntoView({ block: 'center' });
  $('palq').addEventListener('input', () => {
    const q = $('palq').value.toLowerCase();
    for (const b of $('pallist').children) b.hidden = !b.textContent.toLowerCase().includes(q);
  });
  $('pallist').addEventListener('click', (e) => {
    const b = e.target.closest('.palitem');
    if (!b) return;
    ADM('pal').value = b.dataset.id; ADM('pal')._t = performance.now();
    adminSend({ seg: { pal: +b.dataset.id } });
    showPal(); closePop();
  });
});

const QUICK = ['#ff0000', '#ff5000', '#ffa000', '#ffff00', '#00ff00', '#00ffc8', '#00c8ff', '#0000ff', '#8000ff',
  '#ff00ff', '#ff0050', '#ff4f8b', '#ffd2a0', '#ffffff', '#808080', '#000000'];
function openColorPop(i) {
  popCol = i;
  const label = ADM('cols').querySelector(`[data-i="${i}"]`)?.textContent || `Kleur ${i + 1}`;
  openPop(`Kleur: ${label}`, `<div class="swatches">${QUICK.map(c => `<button type="button" data-c="${c}" style="background:${c}" title="${c}"></button>`).join('')}</div>
    <input type="color" id="popcolor">
    ${['R', 'G', 'B'].map((c, k) => `<div class="colrow"><b>${c}</b><input type="range" min="0" max="255" data-k="${k}"></div>`).join('')}
    <div class="colrow"><input type="text" id="pophex" maxlength="7" autocomplete="off"></div>`);
  syncColorPop(true);
  const set = (c, final) => { colVals[i] = c; colT = performance.now(); syncColorPop(true); sendCols(final);
    ADM('cols').querySelector(`[data-i="${i}"] i`).style.background = c; showPal(); };
  $('popbody').querySelector('.swatches').addEventListener('click', (e) => e.target.dataset.c && set(e.target.dataset.c, true));
  $('popcolor').addEventListener('input', () => set($('popcolor').value, false));
  $('popcolor').addEventListener('change', () => set($('popcolor').value, true));
  for (const r of $('popbody').querySelectorAll('input[type=range]')) {
    r.addEventListener('input', () => set(hex([...$('popbody').querySelectorAll('input[type=range]')].map(x => +x.value)), false));
    r.addEventListener('change', () => sendCols(true));
  }
  $('pophex').addEventListener('change', () => {
    const v = $('pophex').value.trim().replace(/^#?/, '#').toLowerCase();
    if (/^#[0-9a-f]{6}$/.test(v)) set(v, true);
  });
}
function syncColorPop(force) {
  if (popCol === null || $('pop').hidden) return;
  if (!force && performance.now() - colT < 1500) return;
  const c = colVals[popCol], v = rgb(c);
  if (document.activeElement !== $('popcolor')) $('popcolor').value = c;
  if (document.activeElement !== $('pophex')) $('pophex').value = c;
  $('popbody').querySelectorAll('input[type=range]').forEach((r, k) => { if (document.activeElement !== r) r.value = v[k]; });
  for (const b of $('popbody').querySelectorAll('.swatches button')) b.classList.toggle('cur', b.dataset.c === c);
}

// ---- presets: save the current look under a name and number, or delete one
async function adminPost(path, body) {
  const r = await fetch(path, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
  if (!r.ok) throw new Error((await r.text()).trim() || `HTTP ${r.status}`);
  return r.json();
}
function msg(el, text, err) { el.textContent = text; el.classList.toggle('err', !!err); }
const usedBy = id => {
  const m = adminMeta?.map, out = [];
  if (!m) return out;
  MAP_ROWS.forEach(([pad, b, label]) => !isTap(pad, b) && (m[pad]?.[b - 1] || []).forEach((p, a) => p === id && out.push(`${label} ${['kort', 'lang', 'dubbel'][a]}`)));
  if (m.flash === id) out.push('Flits');
  return out;
};
function freeId() {
  const used = new Set((adminMeta?.presets || []).map(p => p.id));
  for (let i = 1; i <= 250; i++) if (!used.has(i)) return i;
  return '';
}
ADM('pnew').addEventListener('click', () => { ADM('pid').value = freeId(); ADM('pname').value = ''; ADM('pname').focus(); });
ADM('psave').addEventListener('click', async () => {
  const id = +ADM('pid').value, name = ADM('pname').value.trim();
  if (!(id >= 1 && id <= 250) || !name) return msg(ADM('pmsg'), 'Vul een naam en nummer (1–250) in', true);
  const old = presetName(id);
  if (old && !confirm(`Preset ${id} "${old}" overschrijven met wat nu brandt?`)) return;
  msg(ADM('pmsg'), 'Opslaan…');
  try {
    applyMeta(await adminPost('/drlove/preset', { action: 'save', id, name }));
    ADM('ps').value = String(id);
    msg(ADM('pmsg'), `Opgeslagen als ${id} · ${name}`);
  } catch (e) { msg(ADM('pmsg'), `Mislukt: ${e.message}`, true); }
});
ADM('pdel').addEventListener('click', async () => {
  const id = +ADM('pid').value, name = presetName(id);
  if (!name) return msg(ADM('pmsg'), 'Kies eerst een bestaande preset', true);
  const used = usedBy(id);
  if (!confirm(`Preset ${id} "${name}" verwijderen?${used.length ? `\nLet op, gekoppeld aan: ${used.join(', ')}` : ''}`)) return;
  msg(ADM('pmsg'), 'Verwijderen…');
  try {
    applyMeta(await adminPost('/drlove/preset', { action: 'delete', id }));
    ADM('pname').value = '';
    msg(ADM('pmsg'), `Preset ${id} verwijderd`);
  } catch (e) { msg(ADM('pmsg'), `Mislukt: ${e.message}`, true); }
});

// ---- which preset each ladder button runs (short, long, double) and the flash sync
function renderMap() {
  const m = adminMeta?.map, t = ADM('map');
  if (!m) { t.innerHTML = '<tr><td>Ladder-usermod niet gevonden</td></tr>'; return; }
  const opts = v => `<option value="0">–</option>` + presetItems().map(p => `<option value="${p.id}"${p.id === v ? ' selected' : ''}>${esc(p.n)}</option>`).join('')
    + (v && !presetName(v) ? `<option value="${v}" selected>${v} · (leeg)</option>` : '');
  const ACTS = ['kort', 'lang', 'dubbel'];
  let html = '', pad = '';
  for (const [p, b, label] of MAP_ROWS) {
    if (p !== pad) { pad = p; html += `<tr><th colspan="2">${p.toUpperCase()}</th></tr>`; }
    if (isTap(p, b)) { html += `<tr><td>${esc(label)}</td><td>tap-tempo (lang = reset)</td></tr>`; continue; }
    html += ACTS.map((act, a) => `<tr><td>${a === 0 ? esc(label) : ''} ${act}</td>`
      + `<td><select data-pad="${p}" data-btn="${b}" data-act="${a}" title="${label} ${act}">${opts(m[p]?.[b - 1]?.[a] || 0)}</select></td></tr>`).join('');
  }
  t.innerHTML = html + `<tr><th colspan="2">FLITS</th></tr><tr><td>sync</td><td><select data-pad="flash">${opts(m.flash)}</select></td></tr>`;
}
ADM('map').addEventListener('change', async (e) => {
  const s = e.target, d = s.dataset;
  const body = d.pad === 'flash' ? { pad: 'flash', ps: +s.value } : { pad: d.pad, btn: +d.btn, act: +d.act, ps: +s.value };
  msg(ADM('mmsg'), 'Opslaan…');
  try {
    applyMeta(await adminPost('/drlove/map', body));
    msg(ADM('mmsg'), 'Knop bijgewerkt');
  } catch (err) {
    msg(ADM('mmsg'), `Mislukt: ${err.message}`, true);
    renderMap();
  }
});

function inTextField(e) {
  return (e.target instanceof HTMLInputElement && e.target.type === 'text') || !!e.target.closest?.('#sec-admin, #pop');
}

addEventListener('keydown', (e) => {
  if (e.repeat || inTextField(e) || e.metaKey || e.ctrlKey || e.altKey) return;
  const k = e.key.toLowerCase();
  const l = LADDER_KEYS.find(x => x.key === k);
  const w = WLED_KEYS.find(x => x.key === k);
  if (l) ladderHold(l, true);
  else if (w) wledDown(w);
  else if (k === 'p') togglePower();
  else if (k === 'e' && strobeIndex() >= 0) holdLight(strobeIndex(), true);
  else if (k === 'h') { togglePanel(); return; }
  else return;
  aed.keyDown.set(k, true);
  e.preventDefault();
  // keep focus off panel buttons so a later Space/Enter doesn't trigger e.g. Verbind/Stop
  if (document.activeElement instanceof HTMLButtonElement) document.activeElement.blur();
});
addEventListener('keyup', (e) => {
  const k = e.key.toLowerCase();
  if (!aed.keyDown.delete(k)) return;
  const l = LADDER_KEYS.find(x => x.key === k);
  const w = WLED_KEYS.find(x => x.key === k);
  if (l) ladderHold(l, false);
  else if (w) wledUp(w);
  else if (k === 'e') holdLight(strobeIndex(), false);
  e.preventDefault();
});
// Releasing everything when the tab loses focus avoids a stuck pad (the firmware would flag a fault after 5 s).
addEventListener('blur', () => {
  releasePointerControl();
  for (const k of [...aed.keyDown.keys()]) dispatchEvent(new KeyboardEvent('keyup', { key: k }));
  LADDER_KEYS.forEach(l => ladderHold(l, false));
});

function controlEdge(action, down) {
  if (action.ladder) {
    const l = LADDER_KEYS.find(x => x.ch === action.ladder[0] && x.btn === action.ladder[1]);
    if (l) ladderHold(l, down);
  } else if (action.wled !== undefined) {
    const w = WLED_KEYS.find(x => x.id === action.wled);
    if (w) (down ? wledDown : wledUp)(w);
  } else if (action.power && down) togglePower();
}

// ?debug: expose the screen position of each CAD control for automated tests
if (params.has('debug')) {
  window.drloveControls = () => controlMeshes.concat(triggerMeshes).map(m => {
    m.geometry.computeBoundingBox();
    const p = m.geometry.boundingBox.getCenter(new THREE.Vector3()).applyMatrix4(m.matrixWorld).project(camera);
    const r = renderer.domElement.getBoundingClientRect();
    return { label: m.userData.control?.label ?? 'strobo', x: r.left + (p.x + 1) / 2 * r.width, y: r.top + (1 - p.y) / 2 * r.height,
             pushed: m.position.length() > 0 };
  });
}

// Version and build time of the web bundle (written by release/stage.py); absent when run straight from the repo.
fetch('../version.json', { cache: 'no-store' }).then(r => r.ok ? r.json() : null).catch(() => null).then(v => {
  const t = v && new Date(v.built);
  $('build').textContent = v ? `versie ${v.version} · gebouwd ${t.toLocaleString('nl-NL', { dateStyle: 'medium', timeStyle: 'short' })}` : 'versie: lokaal (repo)';
});

// Game icons in the manual: 8x8 bitmaps (hex rows, bit 7 = left), same as on the front matrix.
for (const icon of document.querySelectorAll('.gicon[data-rows]')) {
  const hex = icon.dataset.rows;
  let rects = '';
  for (let y = 0; y < 8; y++) {
    const row = parseInt(hex.slice(y * 2, y * 2 + 2), 16);
    for (let x = 0; x < 8; x++) if (row & (0x80 >> x)) rects += `<rect x="${x}" y="${y}" width="0.9" height="0.9"/>`;
  }
  icon.innerHTML = `<svg viewBox="0 0 8 8" fill="currentColor">${rects}</svg>`;
}

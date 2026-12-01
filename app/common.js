// common.js - shared by the app (index.html) and the simulator (sim.html)

const DEFAULTS = {
  broker: "wss://broker.hivemq.com:8884/mqtt",
  root: "splashshot/t01-3ec2e5",
};

const CUPS = [1, 2, 3, 4, 5, 6];
const PUCK_NAMES = { 1: "Grey/white", 2: "Blue", 3: "Purple", 4: "White", 5: "Green", 6: "Yellow" };
const BOARD_OF = (n) => (n <= 3 ? "A" : "B");

// Cup centres in units of cup spacing, seen from the WIDE side of the tray
// (the side the Arduinos are on, like the Dec 1 photo): x to the right, y toward the apex.
//   apex:            3
//   middle:        2   4
//   wide side:   1   6   5
const ROW_H = Math.sqrt(3) / 2;
const CUP_POS = { 1: [-1, 0], 6: [0, 0], 5: [1, 0], 2: [-0.5, ROW_H], 4: [0.5, ROW_H], 3: [0, 2 * ROW_H] };

const DEFAULT_CAL = {
  distCm: 150,        // launcher turret pivot -> centre of the NEAREST cup
  spacingCm: 10,      // centre-to-centre distance between neighbouring cups
  facing: "apex",     // which end of the tray points at the launcher: "apex" (cup 3) or "wide" (cups 1, 6, 5)
  turnSign: 1,        // +1: a positive turret angle turns to the launcher's RIGHT; -1: to its LEFT
  centerDeg: 0,       // turret angle that points at the middle of the tray
  mode: "us",         // wheel power mode: "us" (steady ESC value), "rpm" (hold RPM, needs speed sensors), "pulse" (% on)
  rowPower: [1080, 1090, 1100],   // nearest row, middle row, farthest row
  w2Offset: 40,       // "us" mode only: wheel 2 (2200 KV ESC) gets this many µs more/less than wheel 1
  spinMs: 2500,       // how long the wheels spin up before the pusher fires
  stopAfter: true,    // stop the wheels after every shot
  trims: { 1: { deg: 0, pow: 0 }, 2: { deg: 0, pow: 0 }, 3: { deg: 0, pow: 0 }, 4: { deg: 0, pow: 0 }, 5: { deg: 0, pow: 0 }, 6: { deg: 0, pow: 0 } },
};

function fillCal(c) {
  const out = JSON.parse(JSON.stringify(DEFAULT_CAL));
  if (!c) return out;
  for (const k of Object.keys(out)) if (c[k] !== undefined && k !== "trims") out[k] = c[k];
  if (c.trims) for (const n of CUPS) if (c.trims[n]) out.trims[n] = { deg: +c.trims[n].deg || 0, pow: +c.trims[n].pow || 0 };
  return out;
}

// Where each cup is from the launcher: lateral X (cm, + = launcher's right), forward F (cm),
// the row (0 nearest .. 2 farthest), the turret angle and the wheel power to use.
function cupTargets(calIn) {
  const cal = fillCal(calIn);
  const s = +cal.spacingCm, D = +cal.distCm;
  const out = {};
  for (const n of CUPS) {
    const [x, y] = CUP_POS[n];
    let X, depth;
    if (cal.facing === "apex") { X = -x * s; depth = 2 * ROW_H - y; }
    else { X = x * s; depth = y; }
    const F = D + depth * s;
    const row = Math.round(depth / ROW_H);
    const geoDeg = cal.centerDeg + cal.turnSign * (Math.atan2(X, F) * 180 / Math.PI);
    const t = cal.trims[n];
    out[n] = {
      n, X, F, row, depth,
      geoDeg,
      deg: Math.round((geoDeg + t.deg) * 10) / 10,
      geoPower: +cal.rowPower[row],
      power: Math.round(+cal.rowPower[row] + t.pow),
    };
  }
  return out;
}

// launcher command(s) that spin the wheels at a power value, in the chosen mode
function wheelCmd(calIn, power) {
  const cal = fillCal(calIn);
  const p = Math.round(power);
  if (cal.mode === "rpm") return `tb ${p}`;
  if (cal.mode === "pulse") return `pb ${p}`;
  return `m1 ${p};m2 ${Math.round(p + +cal.w2Offset)}`;
}

function powerUnit(mode) { return mode === "rpm" ? "RPM" : mode === "pulse" ? "% on" : "µs"; }

// which cup does a turret angle point at? (used by the simulator)
function cupAtAngle(calIn, deg, onlyThese) {
  const t = cupTargets(calIn);
  let best = null, bestErr = 1e9;
  for (const n of onlyThese || CUPS) {
    const e = Math.abs(t[n].deg - deg);
    if (e < bestErr) { bestErr = e; best = n; }
  }
  return { cup: best, err: bestErr };
}

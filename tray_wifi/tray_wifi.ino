// =====================================================================
// SPLASHSHOT TRAY - WIFI GAME CODE
// Built from splashshot_tray_local.ino (same pins, same hit detection), plus Wi-Fi.
// Upload the SAME code to both tray Arduinos.
//   Board A = cups 1-3 (default).  Board B: type  n4  once in the Serial Monitor (saved).
//
// PIN LAYOUT - each puck is 4 pins in a row (unchanged):
//   Puck slot 1:  D0  D1  = load cell DT/SCK (either order)   D2  D3  = LED yellow/green
//   Puck slot 2:  D4  D5  = load cell DT/SCK                   D6  D7  = LED yellow/green
//   Puck slot 3:  D8  D9  = load cell DT/SCK                   D10 D11 = LED yellow/green
//
// WIFI: edit arduino_secrets.h (network password). The board reports to the app:
//   - a "hit" the moment a cup's load cell sees a ball (weight held 250 ms)
//   - every cup's live weight change, once a second
// The APP decides the score and tells the board which cups to show green.
// If the app goes quiet for 10 s the board falls back to local mode:
// a detected hit turns its own cup green, like the old local code.
//
// Serial Monitor: 9600 baud, "Newline".  Type ? for all commands.
// The app sends the same commands over Wi-Fi (cup numbers are 1-6 there).
// =====================================================================

#include "HX711.h"
#include <EEPROM.h>
#include "net.h"

// ---------------- tuning ----------------
const unsigned long HOLD_MS   = 250;    // weight has to stay on this long to count (ignores bumps)
const long DEFAULT_THR        = 600;    // hit threshold (raw counts) until you calibrate with a ball
const long LIFT_FACTOR        = 40;     // change > 40x threshold = cup lifted / hard bump, not a hit
const int  DRIFT_DIV          = 64;     // slow auto-zero while idle (bigger = slower)
const unsigned long APP_TIMEOUT_MS = 10000;   // no app heartbeat this long = local mode
const unsigned long STATE_EVERY_MS = 1000;

// ---------------- saved settings ----------------
struct Config {
  uint8_t magic;
  uint8_t firstCup;     // 1 on board A, 4 on board B
  uint8_t swapLed[3];   // 1 = yellow/green wires are the other way round
  uint8_t flip[3];      // remembered DT/SCK order (tried first at startup)
  int8_t  sign[3];      // which way a ball moves the reading (+1/-1), 0 = not calibrated
  long    thr[3];       // hit threshold per cup
};
Config cfg;
const uint8_t MAGIC = 0x5B;   // same layout as the local code, so its saved settings carry over

void saveCfg() { EEPROM.put(0, cfg); }
void loadCfg() {
  EEPROM.get(0, cfg);
  if (cfg.magic != MAGIC) {
    cfg.magic = MAGIC; cfg.firstCup = 1;
    for (int p = 0; p < 3; p++) { cfg.swapLed[p] = 0; cfg.flip[p] = 0; cfg.sign[p] = 0; cfg.thr[p] = DEFAULT_THR; }
    saveCfg();
  }
}

// ---------------- state ----------------
HX711 cell[3];
int  dtPin[3] = {-1, -1, -1}, sckPin[3] = {-1, -1, -1};
bool sensorOK[3] = {false, false, false};
long base[3], raw[3], lastRaw[3];
unsigned long lastRead[3], aboveSince[3], calmSince[3];
int settleLeft[3] = {0, 0, 0};    // after power-on / zero: follow this many readings (~10/s) before counting hits
const int SETTLE_READS = 40;      // counts readings, not time, so a long Wi-Fi join can't use it up
bool hit[3] = {false, false, false};          // this board detected a ball (latched until new game)
bool disturbed[3] = {false, false, false};
bool appGreen[3] = {false, false, false};     // what the app says each LED should be
bool appHasLeds = false;
unsigned long appSeenAt = 0;
long gameId = 0;
bool watching = false;
bool liveOn = false;            // app Debug tab: stream every reading (~10/s)
bool stateDirty = true;

int cupNum(int p) { return cfg.firstCup + p; }
String boardName() { return cfg.firstCup == 1 ? "A" : (cfg.firstCup == 4 ? "B" : String(cfg.firstCup)); }
bool junk(long v) { return v == 0 || v == -1 || v == 8388607 || v == -8388608; }
bool appPresent() { return appSeenAt && millis() - appSeenAt < APP_TIMEOUT_MS; }

// print to the Serial Monitor AND the app's log
void say(const String& s) {
  Serial.println(s);
  netPublish(netId + "/log", s);
}

// ---------------- LEDs ----------------
void setLed(int p, bool yellow, bool green) {
  int a = 4 * p + 2, b = 4 * p + 3;
  int yPin = cfg.swapLed[p] ? b : a;
  int gPin = cfg.swapLed[p] ? a : b;
  digitalWrite(yPin, yellow ? HIGH : LOW);
  digitalWrite(gPin, green ? HIGH : LOW);
}

void showLeds() {
  bool blink = (millis() / 400) % 2;
  bool fromApp = appPresent() && appHasLeds;
  for (int p = 0; p < 3; p++) {
    bool green = fromApp ? appGreen[p] : hit[p];
    if (!sensorOK[p] && !green) setLed(p, blink, false);   // no load cell = blinking yellow
    else if (green)             setLed(p, false, true);    // hit = green
    else                        setLed(p, true, false);    // in play = yellow
  }
}

// ---------------- load cells ----------------
bool readCell(int p, long &v, unsigned long timeout) {
  unsigned long t0 = millis();
  while (!cell[p].is_ready()) { if (millis() - t0 > timeout) return false; }
  v = cell[p].read();
  return true;
}

// try one DT/SCK order; true if a real load cell answers
bool tryOrder(int p, int dt, int sck) {
  pinMode(sck, OUTPUT); digitalWrite(sck, LOW);
  pinMode(dt, INPUT_PULLUP);
  unsigned long t0 = millis();
  while (digitalRead(dt) == HIGH) {                 // wait for "data ready"
    if (millis() - t0 > 600) { pinMode(sck, INPUT); return false; }
  }
  cell[p].begin(dt, sck);
  long v, lo = 0, hi = 0; int good = 0, small = 0;
  for (int k = 0; k < 6; k++) {
    if (!readCell(p, v, 400)) break;
    if (junk(v)) continue;
    if (good == 0) { lo = hi = v; }
    lo = min(lo, v); hi = max(hi, v);
    good++;
    if (labs(v) < 2000) small++;
  }
  // real cell: several reads, not tiny, not frozen on one value
  if (good >= 4 && small < good && hi != lo) { dtPin[p] = dt; sckPin[p] = sck; return true; }
  pinMode(sck, INPUT); pinMode(dt, INPUT);
  return false;
}

void zeroCup(int p) {
  if (!sensorOK[p]) return;
  long sum = 0, v; int n = 0;
  for (int k = 0; k < 5; k++) if (readCell(p, v, 400) && !junk(v)) { sum += v; n++; }
  if (n) { base[p] = sum / n; raw[p] = lastRaw[p] = base[p]; }
  lastRead[p] = millis(); aboveSince[p] = 0; disturbed[p] = false;
  settleLeft[p] = SETTLE_READS;
  stateDirty = true;
}

void detectCup(int p) {
  int a = 4 * p, b = 4 * p + 1;
  pinMode(a, INPUT); pinMode(b, INPUT);
  bool f = cfg.flip[p];
  sensorOK[p] = tryOrder(p, f ? b : a, f ? a : b) || tryOrder(p, f ? a : b, f ? b : a);
  String m = "  Cup " + String(cupNum(p)) + " (D" + a + "/D" + b + "): ";
  if (sensorOK[p]) {
    uint8_t nf = (dtPin[p] == b);
    if (nf != cfg.flip[p]) { cfg.flip[p] = nf; saveCfg(); }
    say(m + "load cell OK   DT=D" + dtPin[p] + "  SCK=D" + sckPin[p]);
    zeroCup(p);
  } else {
    say(m + "NO LOAD CELL FOUND - check its power (5V at the HX711) and DT/SCK wires, then type d");
  }
  stateDirty = true;
}

void detectAll() {
  say("Finding load cells...");
  for (int p = 0; p < 3; p++) detectCup(p);
}

// ---------------- network: state + events ----------------
String stateJson() {
  String s = "{\"board\":\"" + boardName() + "\",\"first\":" + cfg.firstCup + ",\"g\":" + gameId;
  s += ",\"app\":" + String(appPresent() ? 1 : 0);
  s += ",\"mac\":\"" + netMac() + "\",\"ip\":\"" + netIp() + "\",\"rssi\":" + WiFi.RSSI();
  s += ",\"up\":" + String(millis() / 1000) + ",\"cups\":[";
  for (int p = 0; p < 3; p++) {
    long delta = raw[p] - base[p];
    long d = cfg.sign[p] ? delta * cfg.sign[p] : delta;
    if (p) s += ",";
    s += "{\"n\":" + String(cupNum(p)) + ",\"ok\":" + (sensorOK[p] ? 1 : 0) + ",\"hit\":" + (hit[p] ? 1 : 0);
    s += ",\"d\":" + String(sensorOK[p] ? d : 0) + ",\"thr\":" + cfg.thr[p] + ",\"cal\":" + (cfg.sign[p] ? 1 : 0);
    s += ",\"bump\":" + String(disturbed[p] ? 1 : 0) + ",\"swap\":" + cfg.swapLed[p];
    s += ",\"raw\":" + String(raw[p]) + ",\"base\":" + String(base[p]) + ",\"sign\":" + String(cfg.sign[p]) + "}";
  }
  s += "]}";
  return s;
}

void publishState() { netPublish(netId + "/state", stateJson(), true); stateDirty = false; }

void reportHit(int p, long d) {
  String e = "{\"t\":\"hit\",\"cup\":" + String(cupNum(p)) + ",\"d\":" + d + ",\"g\":" + gameId + "}";
  netPublish(netId + "/event", e, false, 1);
  stateDirty = true;
}

// ---------------- game logic ----------------
void updateCup(int p) {
  if (!sensorOK[p]) return;
  if (!cell[p].is_ready()) {
    if (millis() - lastRead[p] > 2000) {
      sensorOK[p] = false; stateDirty = true;
      say("!! Cup " + String(cupNum(p)) + " load cell stopped answering - fix wires/power, then type d");
    }
    return;
  }
  long v = cell[p].read();
  if (junk(v)) return;
  lastRead[p] = millis();
  lastRaw[p] = raw[p]; raw[p] = v;

  // just powered on or zeroed: load cells drift while they warm up, so track it instead of calling it a hit
  if (settleLeft[p] > 0) { settleLeft[p]--; base[p] += (v - base[p]) / 4; aboveSince[p] = 0; return; }

  long thr   = cfg.thr[p];
  long delta = v - base[p];
  long d     = cfg.sign[p] ? delta * cfg.sign[p] : labs(delta);
  long calmBand = max(thr / 2, 100L);

  // huge change = cup lifted or table bumped hard -> wait until it settles
  if (labs(delta) > thr * LIFT_FACTOR || disturbed[p]) {
    if (!disturbed[p]) { disturbed[p] = true; calmSince[p] = 0; aboveSince[p] = 0; stateDirty = true; }
    if (labs(v - lastRaw[p]) < calmBand) {
      if (!calmSince[p]) calmSince[p] = millis();
      else if (millis() - calmSince[p] > 1500) {
        disturbed[p] = false; stateDirty = true;                      // settled again
        if (labs(delta) > thr * LIFT_FACTOR) { base[p] = v; }         // new resting weight (cup swapped/refilled)
      }
    } else calmSince[p] = 0;
    return;
  }

  if (hit[p]) return;                         // already reported this game

  if (d > thr) {
    if (!aboveSince[p]) aboveSince[p] = millis();
    else if (millis() - aboveSince[p] >= HOLD_MS) {
      hit[p] = true;
      Serial.print("*** CUP "); Serial.print(cupNum(p)); Serial.println(" HIT! ***");
      reportHit(p, d);
    }
  } else {
    aboveSince[p] = 0;
    // follow slow drift: small changes, and (once ball-calibrated) any change in the NON-ball direction
    if (d < thr / 2) base[p] += delta / DRIFT_DIV;
  }
}

void newGame(long g) {
  gameId = g;
  for (int p = 0; p < 3; p++) { hit[p] = false; zeroCup(p); }
  say(">> NEW GAME " + String(g) + " on board " + boardName() + " - all cups yellow, zeroed.");
  publishState();
}

// ---------------- tools ----------------
void identify() {
  say(">> LED CHECK on board " + boardName() + ": each cup shows YELLOW, then GREEN.");
  for (int p = 0; p < 3; p++) setLed(p, false, false);
  for (int p = 0; p < 3; p++) {
    say("   Cup " + String(cupNum(p)) + " -> should be YELLOW now");
    setLed(p, true, false); delay(1500);
    say("   Cup " + String(cupNum(p)) + " -> should be GREEN now");
    setLed(p, false, true); delay(1500);
    setLed(p, false, false);
  }
  say(">> If a cup showed the colors backwards, swap it (c<cup>, or 'Swap colours' in the app)");
}

void calibrate(int p) {
  if (!sensorOK[p]) { say(">> Cup " + String(cupNum(p)) + " has no load cell found. Fix it first (d)."); return; }
  say(">> CALIBRATE cup " + String(cupNum(p)) + ": cup (with water) on the puck, NO ball, hands off...");
  delay(1500);
  zeroCup(p);
  say(">> Now gently PLACE a ping pong ball in cup " + String(cupNum(p)) + " (5 seconds)...");
  unsigned long t0 = millis();
  while (millis() - t0 < 5000) { setLed(p, false, (millis() / 200) % 2); }
  say(">> Measuring - hands off...");
  long sum = 0, v; int n = 0;
  t0 = millis();
  while (millis() - t0 < 1500) { if (readCell(p, v, 300) && !junk(v)) { sum += v - base[p]; n++; } }
  if (!n) { say(">> No readings - check the load cell."); return; }
  long ball = sum / n;
  say(">> Ball changed the reading by " + String(ball));
  if (labs(ball) < 100) {
    say(">> That's too small to trust. Try again, or set the threshold by hand (e.g. t" + String(cupNum(p)) + " 300)");
    return;
  }
  cfg.sign[p] = ball > 0 ? 1 : -1;
  cfg.thr[p]  = labs(ball) / 2;
  saveCfg();
  say(">> Saved. Cup " + String(cupNum(p)) + " now counts a hit above " + String(cfg.thr[p]) + ". Take the ball out, then Zero.");
  stateDirty = true;
}

void status() {
  Serial.println("----------------------------------------------------------");
  Serial.print("Board "); Serial.print(boardName()); Serial.print(" | Wi-Fi ");
  Serial.print(netWifiUp() ? "OK " + netIp() : String("down")); Serial.print(" | MQTT ");
  Serial.print(netUp() ? "OK" : "down"); Serial.print(" | app ");
  Serial.print(appPresent() ? "connected" : "not seen (local mode)");
  Serial.print(" | MAC "); Serial.println(netMac());
  for (int p = 0; p < 3; p++) {
    Serial.print("Cup "); Serial.print(cupNum(p)); Serial.print(" | ");
    if (sensorOK[p]) {
      Serial.print("cell DT=D"); Serial.print(dtPin[p]); Serial.print(" SCK=D"); Serial.print(sckPin[p]);
      long delta = raw[p] - base[p];
      Serial.print(" | change "); Serial.print(cfg.sign[p] ? delta * cfg.sign[p] : delta);
    } else Serial.print("NO LOAD CELL");
    Serial.print(" | hit at > "); Serial.print(cfg.thr[p]);
    Serial.print(cfg.sign[p] ? " (calibrated)" : " (default)");
    Serial.print(" | "); Serial.print(hit[p] ? "HIT detected" : "in play");
    Serial.println(cfg.swapLed[p] ? " | LED colors swapped" : "");
  }
  Serial.println("----------------------------------------------------------");
}

void help() {
  Serial.println(F("================ SPLASHSHOT TRAY (WiFi) ================"));
  Serial.println(F("r        new game (all cups yellow, re-zero)"));
  Serial.println(F("z        re-zero load cells (cups in place, no balls, hands off)   z2 = just cup 2"));
  Serial.println(F("i        LED check: each cup goes yellow then green"));
  Serial.println(F("c2       cup 2's yellow/green are backwards -> swap them (saved)"));
  Serial.println(F("b2       calibrate cup 2 with a ping pong ball (saved)"));
  Serial.println(F("t2 400   set cup 2's hit threshold by hand (saved); t2 400 + = only count rises"));
  Serial.println(F("h2       mark cup 2 hit / not hit by hand   (h2 1 / h2 0)"));
  Serial.println(F("d        re-find load cells (after moving DT/SCK wires)"));
  Serial.println(F("w        watch live numbers on/off (for tuning)"));
  Serial.println(F("n4       this board's first cup number: 1 on board A, 4 on board B (saved)"));
  Serial.println(F("m        print this board's Wi-Fi MAC address"));
  Serial.println(F("s        status          ?  this help"));
  Serial.println(F("========================================================="));
}

// fromNet: cup numbers are always 1-6, and commands for the other board's cups are ignored
int cupIndex(int n, bool fromNet) {
  if (n >= cfg.firstCup && n < cfg.firstCup + 3) return n - cfg.firstCup;
  if (!fromNet && n >= 1 && n <= 3) return n - 1;
  return -1;
}

void handleCommand(String s, bool fromNet) {
  s.trim();
  if (s.length() == 0) return;
  char c = s.charAt(0);
  String rest = s.substring(1); rest.trim();
  int n = rest.toInt();
  int sp = rest.indexOf(' ');
  bool hasV2 = sp >= 0;
  long v2 = hasV2 ? rest.substring(sp + 1).toInt() : 0;
  int p = cupIndex(n, fromNet);
  bool needCup = (c == 'c' || c == 'b' || c == 't' || c == 'h');
  if (needCup && p < 0) { if (!fromNet) Serial.println(">> Which cup? e.g. c2"); return; }

  if (c == 'r') newGame(rest.length() ? rest.toInt() : gameId + 1);
  else if (c == 'z') {
    if (rest.length()) { if (p < 0) return; zeroCup(p); say(">> Cup " + String(cupNum(p)) + " zeroed."); }
    else { for (int k = 0; k < 3; k++) zeroCup(k); say(">> Board " + boardName() + " zeroed."); }
    publishState();
  }
  else if (c == 'i') identify();
  else if (c == 'c') {
    cfg.swapLed[p] = !cfg.swapLed[p]; saveCfg(); stateDirty = true;
    say(">> Cup " + String(cupNum(p)) + " colors swapped (saved).");
  }
  else if (c == 'b') calibrate(p);
  else if (c == 't') {
    if (v2 <= 0) { say(">> Give a number, e.g. t2 400"); return; }
    cfg.thr[p] = v2;
    // optional direction: "t2 400 +" = a ball pushes the reading UP (only rises count), "-" = down, nothing = keep
    if (rest.endsWith("+")) cfg.sign[p] = 1;
    else if (rest.endsWith("-")) cfg.sign[p] = -1;
    saveCfg(); stateDirty = true;
    say(">> Cup " + String(cupNum(p)) + " threshold = " + String(v2) + (cfg.sign[p] ? (cfg.sign[p] > 0 ? ", counts rises only" : ", counts drops only") : ", counts either way"));
  }
  else if (c == 'h') {
    hit[p] = hasV2 ? (v2 != 0) : !hit[p];
    if (!hit[p]) { aboveSince[p] = 0; }
    stateDirty = true;
    if (!fromNet) { Serial.print(">> Cup "); Serial.print(cupNum(p)); Serial.println(hit[p] ? " marked HIT" : " back in play"); }
  }
  else if (c == 'd') { detectAll(); publishState(); }
  else if (c == 'w') { watching = !watching; Serial.println(watching ? ">> Watching (w to stop)" : ">> Watch off"); }
  else if (c == 'n') {
    if (n < 1 || n > 99) { Serial.println(">> e.g. n4"); return; }
    cfg.firstCup = n; saveCfg();
    say(">> This board is now cups " + String(n) + "-" + String(n + 2) + ". Restarting as board " + boardName() + "...");
    delay(800);
    NVIC_SystemReset();
  }
  else if (c == 'm') { Serial.print("MAC: "); Serial.println(netMac()); }
  else if (c == 'l') { liveOn = rest.toInt() != 0; }   // l1 / l0: live stream for the app's Debug tab
  else if (c == 'g') {   // app re-syncs a board that rebooted mid-game; anything it latched before that is stale
    gameId = rest.toInt();
    for (int k = 0; k < 3; k++) { hit[k] = false; aboveSince[k] = 0; }
    stateDirty = true;
  }   // app re-syncs a board that rebooted mid-game
  else if (c == 's') { status(); publishState(); }
  else if (c == '?') help();
  else if (!fromNet) Serial.println(">> Unknown command. Type ? for help.");
}

// ---------------- network handlers ----------------
void onNetMessage(const String& topic, const String& payload) {
  if (topic == "app/hb") {
    bool wasPresent = appPresent();
    appSeenAt = millis();
    if (!wasPresent) stateDirty = true;
  } else if (topic == "tray/leds") {
    // "100100" = cups 1..6, '1' = green. The app re-sends it every few seconds.
    appSeenAt = millis();
    for (int p = 0; p < 3; p++) {
      int i = cupNum(p) - 1;
      if (i >= 0 && i < (int)payload.length()) appGreen[p] = payload.charAt(i) == '1';
    }
    appHasLeds = true;
  } else if (topic == "tray/cmd") {
    appSeenAt = millis();
    handleCommand(payload, true);
  }
}

void onNetConnect() {
  publishState();
  say(">> Board " + boardName() + " online (cups " + String(cfg.firstCup) + "-" + String(cfg.firstCup + 2) + ").");
}

// ---------------- main ----------------
void setup() {
  Serial.begin(9600);
  delay(1500);
  Serial.println("Booting...");
  randomSeed(micros() ^ analogRead(A0));
  loadCfg();
  for (int p = 0; p < 3; p++) {
    pinMode(4 * p + 2, OUTPUT); pinMode(4 * p + 3, OUTPUT);
    setLed(p, false, false);
  }
  delay(500);   // let the HX711s power up
  Serial.print("SPLASHSHOT TRAY - this board = "); Serial.print(boardName());
  Serial.print(", cups "); Serial.print(cfg.firstCup); Serial.print("-"); Serial.println(cfg.firstCup + 2);
  detectAll();
  help();
  newGame(0);

  netSubs[0] = "tray/cmd"; netSubs[1] = "tray/leds"; netSubs[2] = "app/hb"; netSubCount = 3;
  netOnMessage = onNetMessage;
  netOnConnect = onNetConnect;
  netBegin("tray/" + boardName());
}

void loop() {
  if (Serial.available()) handleCommand(Serial.readStringUntil('\n'), false);

  for (int p = 0; p < 3; p++) updateCup(p);
  showLeds();
  netLoop();

  static unsigned long lastState = 0;
  if (stateDirty || millis() - lastState > STATE_EVERY_MS) {
    if (netUp()) { lastState = millis(); publishState(); }
  }

  // live stream: "raw,change" for each of this board's 3 cups, ~10 times a second
  if (liveOn && !appPresent()) liveOn = false;
  if (liveOn && netUp()) {
    static unsigned long lastLive = 0;
    if (millis() - lastLive >= 100) {
      lastLive = millis();
      String m;
      for (int p = 0; p < 3; p++) {
        long delta = raw[p] - base[p];
        if (p) m += ",";
        m += String(sensorOK[p] ? raw[p] : 0) + "," + String(sensorOK[p] ? (cfg.sign[p] ? delta * cfg.sign[p] : delta) : 0);
      }
      netPublish(netId + "/live", m);
    }
  }

  if (watching) {
    static unsigned long last = 0;
    if (millis() - last > 300) {
      last = millis();
      for (int p = 0; p < 3; p++) {
        Serial.print("C"); Serial.print(cupNum(p)); Serial.print(": ");
        if (!sensorOK[p]) Serial.print("--      ");
        else {
          long delta = raw[p] - base[p];
          Serial.print(cfg.sign[p] ? delta * cfg.sign[p] : delta);
          Serial.print("/"); Serial.print(cfg.thr[p]);
          if (disturbed[p]) Serial.print(" (bumped)");
          if (hit[p]) Serial.print(" HIT");
        }
        Serial.print("   ");
      }
      Serial.println();
    }
  }
}

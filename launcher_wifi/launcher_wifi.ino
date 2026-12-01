// =====================================================================
// SPLASHSHOT LAUNCHER - WIFI
// Built from launcher_test.ino (same pins and commands), plus:
//   - Wi-Fi: the app aims, spins and fires it (manual or auto), see net.h / arduino_secrets.h
//   - servo ball pusher on D11:  fire
//   - one-shot sequence:  shoot <deg> <spinMs> <stop>  = aim, wait for the wheels, fire, report
//   - settings saved in EEPROM (servo angles, limits, slowest/cap values, directions)
//   - safety: wheels stop if the app that started them goes silent for 10 s
//
// PINS
//   ESC 1 -> D9 (1000 KV), ESC 2 -> D10 (2200 KV), 12 V from the Dell supply
//   ULN2003 IN1-IN4 -> D4-D7 (turret stepper)
//   Speed sensors D0 -> D2 (motor 1), D3 (motor 2)
//   Servo pusher signal -> D11  (servo + to 5V, - to GND)
//
// Serial Monitor: 115200 baud, "Newline". Type ? for help.
// Before each session: jog the turret straight with j, then z (or use the app).
// =====================================================================

#include <Servo.h>
#include <EEPROM.h>
#include "FspTimer.h"
#include "net.h"

void say(const String& s) {
  Serial.println(s);
  netPublish("launcher/log", s);
}

// ======================= SAVED SETTINGS =======================
struct LCfg {
  uint8_t magic;
  int  cap[2], runUs[2];
  int  servoRest, servoPush, pushMs;
  float limitDeg;
  int  sDirSign;
  unsigned int sDelayUs;
  int  pulsesPerRev;
};
LCfg lc;
const uint8_t LMAGIC = 0x6C;
void saveL() { EEPROM.put(0, lc); }
void loadL() {
  EEPROM.get(0, lc);
  if (lc.magic != LMAGIC) {
    lc.magic = LMAGIC;
    lc.cap[0] = 1300; lc.cap[1] = 1250;      // safety caps (motor 2 = 2200KV, lower cap)
    lc.runUs[0] = 1080; lc.runUs[1] = 1120;  // slowest reliable value per motor
    lc.servoRest = 20; lc.servoPush = 110; lc.pushMs = 350;
    lc.limitDeg = 25.0; lc.sDirSign = 1; lc.sDelayUs = 4000; lc.pulsesPerRev = 1;
    saveL();
  }
}

extern bool stateDirty;

// ======================= FLYWHEELS =======================
Servo esc1, esc2;
Servo* esc[2] = {&esc1, &esc2};
const int ESC_PIN[2]  = {9, 10};
const int SENS_PIN[2] = {2, 3};
const int OFF_US = 1000;

int  mode[2]  = {0, 0};         // 0 off, 1 steady, 2 pulse, 3 hold RPM, 4 direction bump
int  cur[2]   = {OFF_US, OFF_US};
int  tgt[2]   = {OFF_US, OFF_US};
int  duty[2]  = {50, 50};
long rpmTarget[2] = {1000, 1000};
unsigned long bumpEnd[2] = {0, 0};
unsigned long spinStartedAt = 0;   // when the wheels last went from off to on
bool wheelsFromNet = false;        // started by the app -> stop if the app disappears
const unsigned long PULSE_PERIOD_MS = 300;   // on/coast cycle for pulse mode (shorter = steadier speed)
const char* MODE_NAME[] = {"OFF", "STEADY", "PULSE", "HOLD-RPM", "DIR-CHECK"};

volatile unsigned long lastEdge[2] = {0, 0}, period[2] = {0, 0}, cnt[2] = {0, 0};
void s0() { unsigned long n = micros(), d = n - lastEdge[0]; if (d > 1000) { period[0] = d; lastEdge[0] = n; cnt[0]++; } }
void s1() { unsigned long n = micros(), d = n - lastEdge[1]; if (d > 1000) { period[1] = d; lastEdge[1] = n; cnt[1]++; } }
bool sensorWatch = false;

long rpm(int i) {
  noInterrupts(); unsigned long p = period[i], last = lastEdge[i]; interrupts();
  if (p == 0 || micros() - last > 500000UL) return 0;
  return (long)(60000000.0 / ((double)p * lc.pulsesPerRev));
}
bool wheelsOn() { return mode[0] != 0 || mode[1] != 0; }

void sensorCheckPrint() {
  static unsigned long last = 0;
  if (!sensorWatch || millis() - last < 250) return;
  last = millis();
  noInterrupts(); unsigned long c0 = cnt[0], c1 = cnt[1]; interrupts();
  Serial.print("S1(D2) "); Serial.print(digitalRead(SENS_PIN[0]) ? "HIGH" : "LOW ");
  Serial.print("  count "); Serial.print(c0);
  Serial.print("   |   S2(D3) "); Serial.print(digitalRead(SENS_PIN[1]) ? "HIGH" : "LOW ");
  Serial.print("  count "); Serial.print(c1);
  Serial.print("   |   RPM "); Serial.print(rpm(0)); Serial.print(" / "); Serial.println(rpm(1));
}

void wheelsApply(char which, int m, long v) {
  bool wasOn = wheelsOn();
  for (int i = 0; i < 2; i++) {
    if (!(which == 'b' || which == '1' + i)) continue;
    mode[i] = m;
    if (m == 1) {
      if (v > lc.cap[i]) Serial.println("  (limited by safety cap)");
      tgt[i] = constrain((int)v, OFF_US, lc.cap[i]);
    }
    if (m == 2) duty[i] = constrain((int)v, 0, 100);
    if (m == 3) rpmTarget[i] = constrain(v, 0L, 6000L);
    if (m == 4) bumpEnd[i] = millis() + 2000;
  }
  if (!wasOn && wheelsOn()) spinStartedAt = millis();
}

void wheelsService() {
  static unsigned long lastCtl = 0;
  if (millis() - lastCtl < 20) return;
  lastCtl = millis();
  unsigned long ph = millis() % PULSE_PERIOD_MS;
  for (int i = 0; i < 2; i++) {
    int out = OFF_US;
    if (mode[i] == 1) {
      if (cur[i] < tgt[i]) cur[i] = min(cur[i] + 5, tgt[i]);
      if (cur[i] > tgt[i]) cur[i] = max(cur[i] - 5, tgt[i]);
      out = cur[i];
    } else {
      cur[i] = OFF_US;
      if (mode[i] == 2 && ph < PULSE_PERIOD_MS * (unsigned long)duty[i] / 100) out = lc.runUs[i];
      if (mode[i] == 3 && rpm(i) < rpmTarget[i]) out = lc.runUs[i];
      if (mode[i] == 4) {
        if (millis() < bumpEnd[i]) out = lc.runUs[i];
        else { mode[i] = 0; say(">> Motor " + String(i + 1) + " direction check done"); }
      }
    }
    esc[i]->writeMicroseconds(out);
  }
}

void wheelsOff() {
  for (int i = 0; i < 2; i++) { mode[i] = 0; tgt[i] = OFF_US; cur[i] = OFF_US; esc[i]->writeMicroseconds(OFF_US); }
  wheelsFromNet = false;
}

// ======================= TURRET STEPPER =======================
const int IN1 = 4, IN2 = 5, IN3 = 6, IN4 = 7;
const float STEPS_PER_DEG = 2048.0 * 5.0 / 360.0;   // full steps, 5:1 gears (~28.4)
const uint8_t SEQ[4][4] = { {1,1,0,0}, {0,1,1,0}, {0,0,1,1}, {1,0,0,1} };
volatile int  sPhase = 0;
volatile long sPos = 0, sGoal = 0;
unsigned long pauseUntil = 0;
volatile bool coilsOn = false;
bool oscillate = false;
FspTimer stepTimer;
bool stepTimerOk = false;
int  oscDir = 1;
float seqDeg[3]; int seqLen = 0, seqIdx = 0;

void coils(int p) {
  digitalWrite(IN1, SEQ[p][0]); digitalWrite(IN2, SEQ[p][1]);
  digitalWrite(IN3, SEQ[p][2]); digitalWrite(IN4, SEQ[p][3]);
}
void releaseCoils() { digitalWrite(IN1, LOW); digitalWrite(IN2, LOW); digitalWrite(IN3, LOW); digitalWrite(IN4, LOW); coilsOn = false; }
float aimDeg() { return sPos / STEPS_PER_DEG; }
float goalDeg() { return sGoal / STEPS_PER_DEG; }
long degToSteps(float d) { return lround(constrain(d, -lc.limitDeg, lc.limitDeg) * STEPS_PER_DEG); }
bool turretMoving() { return sPos != sGoal || seqIdx < seqLen || oscillate; }

void aimTo(float d) {
  if (d > lc.limitDeg || d < -lc.limitDeg) say("  (aim limited to +/- " + String(lc.limitDeg, 0) + " deg)");
  seqLen = seqIdx = 0; oscillate = false;
  sGoal = degToSteps(d);
}

// One step per timer tick, in an interrupt, so Wi-Fi work in loop() can't slow the turret down.
volatile bool stepHold = false;    // true while loop() wants the turret parked (pause between sweep legs)
void stepISR(timer_callback_args_t*) {
  if (stepHold || sPos == sGoal) return;
  int d = (sGoal > sPos) ? 1 : -1;
  sPhase = (sPhase + d * lc.sDirSign + 4) % 4;
  coils(sPhase);
  coilsOn = true;
  sPos += d;
}

bool startStepTimer() {
  uint8_t type = GPT_TIMER;
  int8_t ch = FspTimer::get_available_timer(type);
  if (ch < 0) { type = AGT_TIMER; ch = FspTimer::get_available_timer(type, true); }
  if (ch < 0) return false;
  if (!stepTimer.begin(TIMER_MODE_PERIODIC, type, ch, 1000000.0f / lc.sDelayUs, 0.0f, stepISR)) return false;
  stepTimer.setup_overflow_irq();
  stepTimer.open();
  return stepTimer.start();
}

// fallback if no timer is free: step from loop() like before
unsigned long sLastStepUs = 0;
void stepFromLoop() {
  if (sPos == sGoal || micros() - sLastStepUs < lc.sDelayUs) return;
  sLastStepUs = micros();
  timer_callback_args_t* none = nullptr;
  stepISR(none);
}

void stepperService() {
  if (!stepTimerOk) stepFromLoop();
  stepHold = millis() < pauseUntil;
  if (stepHold) return;
  if (sPos == sGoal) {
    if (seqIdx < seqLen) { sGoal = degToSteps(seqDeg[seqIdx++]); pauseUntil = millis() + 300; return; }
    if (oscillate)       { oscDir = -oscDir; sGoal = degToSteps(oscDir * lc.limitDeg); pauseUntil = millis() + 300; return; }
    if (coilsOn) { noInterrupts(); releaseCoils(); interrupts(); Serial.print(">> Aim at "); Serial.print(aimDeg(), 1); Serial.println(" deg"); stateDirty = true; }
    return;
  }
}

// ======================= PUSHER + SHOT SEQUENCE =======================
Servo pusher;
const int PUSHER_PIN = 11;
int shootState = 0;               // 0 idle, 1 waiting for aim + wheels, 2 pushing, 3 retracting
unsigned long shootT = 0, shootSpinMs = 0, shootDeadline = 0;
bool shootStop = false;
long shotCount = 0;

void startFire() {
  pusher.write(lc.servoPush);
  shootState = 2; shootT = millis();
}

void startShoot(float deg, unsigned long spinMs, bool stopAfter) {
  if (!wheelsOn()) { say("!! Shoot cancelled: the wheels aren't spinning."); return; }
  aimTo(deg);
  shootSpinMs = spinMs; shootStop = stopAfter;
  shootState = 1; shootDeadline = millis() + 15000;
  say(">> Shooting at " + String(deg, 1) + " deg...");
}

void shootService() {
  if (shootState == 1) {
    if (millis() > shootDeadline) { shootState = 0; say("!! Shot timed out (turret didn't arrive?)"); return; }
    if (!turretMoving() && millis() - spinStartedAt >= shootSpinMs) startFire();
  } else if (shootState == 2 && millis() - shootT >= (unsigned long)lc.pushMs) {
    pusher.write(lc.servoRest);
    shootState = 3; shootT = millis();
  } else if (shootState == 3 && millis() - shootT >= 250) {
    shootState = 0;
    shotCount++;
    netPublish("launcher/event", "{\"t\":\"shot\",\"n\":" + String(shotCount) + ",\"deg\":" + String(aimDeg(), 1) + "}", false, 1);
    say(">> FIRED shot " + String(shotCount) + " at " + String(aimDeg(), 1) + " deg");
    if (shootStop) wheelsOff();
  }
}

// ======================= COMMON =======================
bool stateDirty = true;
unsigned long appSeenAt = 0;
bool appPresent() { return appSeenAt && millis() - appSeenAt < 10000; }

void stopAll() {
  wheelsOff();
  noInterrupts(); sGoal = sPos; releaseCoils(); interrupts(); seqLen = seqIdx = 0; oscillate = false;
  shootState = 0; pusher.write(lc.servoRest);
  say(">> STOP: wheels off, turret stopped, pusher back");
}

String stateJson() {
  String s = "{\"aim\":" + String(aimDeg(), 2) + ",\"goal\":" + String(goalDeg(), 2);
  s += ",\"moving\":" + String(turretMoving() ? 1 : 0) + ",\"limit\":" + String(lc.limitDeg, 1) + ",\"sdelay\":" + lc.sDelayUs;
  s += ",\"shoot\":" + String(shootState) + ",\"shots\":" + shotCount;
  s += ",\"app\":" + String(appPresent() ? 1 : 0) + ",\"w\":[";
  for (int i = 0; i < 2; i++) {
    if (i) s += ",";
    s += "{\"m\":\"" + String(MODE_NAME[mode[i]]) + "\",\"us\":" + (mode[i] == 1 ? cur[i] : 0);
    s += ",\"tgt\":" + String(mode[i] == 1 ? tgt[i] : mode[i] == 2 ? duty[i] : mode[i] == 3 ? rpmTarget[i] : 0);
    noInterrupts(); unsigned long pc = cnt[i]; interrupts();
    s += ",\"rpm\":" + String(rpm(i)) + ",\"run\":" + lc.runUs[i] + ",\"cap\":" + lc.cap[i] + ",\"pulses\":" + pc + "}";
  }
  s += "],\"servo\":[" + String(lc.servoRest) + "," + lc.servoPush + "," + lc.pushMs + "]";
  s += ",\"mac\":\"" + netMac() + "\",\"ip\":\"" + netIp() + "\",\"rssi\":" + WiFi.RSSI();
  s += ",\"up\":" + String(millis() / 1000) + "}";
  return s;
}

void status() {
  for (int i = 0; i < 2; i++) {
    Serial.print("Wheel "); Serial.print(i + 1); Serial.print(": "); Serial.print(MODE_NAME[mode[i]]);
    if (mode[i] == 1) { Serial.print(" "); Serial.print(tgt[i]); Serial.print(" us"); }
    if (mode[i] == 2) { Serial.print(" "); Serial.print(duty[i]); Serial.print("%"); }
    if (mode[i] == 3) { Serial.print(" target "); Serial.print(rpmTarget[i]); Serial.print(" RPM"); }
    Serial.print(" | run "); Serial.print(lc.runUs[i]); Serial.print(" | cap "); Serial.print(lc.cap[i]);
    Serial.print(" | RPM "); Serial.println(rpm(i));
  }
  Serial.print("Turret: "); Serial.print(aimDeg(), 1); Serial.print(" deg | limit +/-");
  Serial.print(lc.limitDeg, 0); Serial.print(" | delay "); Serial.print(lc.sDelayUs);
  Serial.print(" us | sweep "); Serial.println(oscillate ? "ON" : "off");
  Serial.print("Pusher: rest "); Serial.print(lc.servoRest); Serial.print(" push "); Serial.print(lc.servoPush);
  Serial.print(" for "); Serial.print(lc.pushMs); Serial.print(" ms | shots "); Serial.println(shotCount);
  Serial.print("Wi-Fi "); Serial.print(netWifiUp() ? "OK " + netIp() : String("down"));
  Serial.print(" | MQTT "); Serial.print(netUp() ? "OK" : "down");
  Serial.print(" | app "); Serial.print(appPresent() ? "connected" : "not seen");
  Serial.print(" | MAC "); Serial.println(netMac());
  stateDirty = true;
}

void help() {
  Serial.println(F("=========== LAUNCHER (WiFi) ==========="));
  Serial.println(F("--- FLYWHEELS ---"));
  Serial.println(F("d1 / d2    direction check (2 s slow spin)"));
  Serial.println(F("m1 1150    wheel 1 steady (m2 = wheel 2, b 1150 = both)"));
  Serial.println(F("p1 40      pulse mode 40% = slower (p2, pb)"));
  Serial.println(F("t1 1500    hold RPM with speed sensor (t2, tb)"));
  Serial.println(F("r1 1080    set slowest reliable value (r2)   c1 1350  raise cap (c2)   (saved)"));
  Serial.println(F("k 1        speed sensor pulses per turn (saved)"));
  Serial.println(F("e          SENSOR CHECK on/off (pin state + count, spin by hand)"));
  Serial.println(F("--- TURRET ---"));
  Serial.println(F("a 10       aim to +10 deg      h  aim back to centre (0)"));
  Serial.println(F("j 2        jog +2 deg (j -2)   z  call this spot the centre"));
  Serial.println(F("w          one sweep  -limit -> +limit -> 0"));
  Serial.println(F("o          continuous sweep on/off"));
  Serial.println(F("l 25       turret limit (deg)  v 4000  step delay us   f  flip turret dir  (saved)"));
  Serial.println(F("--- PUSHER / SHOOTING ---"));
  Serial.println(F("fire                 push one ball (wheels should be spinning)"));
  Serial.println(F("servo 20 110 350     pusher rest angle, push angle, push time ms (saved)"));
  Serial.println(F("shoot 8 2000 1       aim to 8 deg, wait until wheels spun 2000 ms, fire, then stop wheels (1) or keep (0)"));
  Serial.println(F("--- BOTH ---"));
  Serial.println(F("off        wheels off (turret stays)"));
  Serial.println(F("x          STOP EVERYTHING     s  status     ?  help     mac  print MAC"));
}

void handleLine(String line, bool fromNet) {
  line.trim();
  if (line.length() == 0) return;

  // word commands first
  if (line.startsWith("fire")) {
    if (!wheelsOn()) say("  (warning: wheels aren't spinning)");
    startFire(); shootStop = false; return;
  }
  if (line.startsWith("shoot")) {
    String a = line.substring(5); a.trim();
    float deg = a.toFloat();
    int sp1 = a.indexOf(' ');
    unsigned long spin = sp1 >= 0 ? (unsigned long)a.substring(sp1 + 1).toInt() : 2000;
    int sp2 = sp1 >= 0 ? a.indexOf(' ', sp1 + 1) : -1;
    bool stopAfter = sp2 >= 0 ? a.substring(sp2 + 1).toInt() != 0 : true;
    startShoot(deg, spin, stopAfter);
    return;
  }
  if (line.startsWith("servo")) {
    String a = line.substring(5); a.trim();
    int s1 = a.indexOf(' '), s2 = s1 >= 0 ? a.indexOf(' ', s1 + 1) : -1;
    if (a.length()) lc.servoRest = constrain((int)a.toInt(), 0, 180);
    if (s1 >= 0) lc.servoPush = constrain((int)a.substring(s1 + 1).toInt(), 0, 180);
    if (s2 >= 0) lc.pushMs = constrain((int)a.substring(s2 + 1).toInt(), 100, 2000);
    saveL(); pusher.write(lc.servoRest); stateDirty = true;
    say(">> Pusher: rest " + String(lc.servoRest) + ", push " + String(lc.servoPush) + ", " + String(lc.pushMs) + " ms (saved)");
    return;
  }
  if (line.startsWith("off")) { wheelsOff(); say(">> Wheels off"); stateDirty = true; return; }
  if (line.startsWith("mac")) { Serial.print("MAC: "); Serial.println(netMac()); return; }

  char c = line.charAt(0);
  char w = line.length() > 1 ? line.charAt(1) : ' ';
  bool one2 = (w == '1' || w == '2');
  bool who  = one2 || w == 'b';
  long  v2 = line.substring(2).toInt();
  float f1 = line.substring(1).toFloat();
  bool wheelCmd = true;
  // flywheels
  if      (c == 'd' && one2) wheelsApply(w, 4, 0);
  else if (c == 'm' && one2) wheelsApply(w, 1, v2);
  else if (c == 'b')         wheelsApply('b', 1, line.substring(1).toInt());
  else if (c == 'p' && who)  wheelsApply(w, 2, v2);
  else if (c == 't' && who)  wheelsApply(w, 3, v2);
  else wheelCmd = false;
  if (wheelCmd) { wheelsFromNet = fromNet && wheelsOn(); stateDirty = true; if (!fromNet) status(); return; }

  if      (c == 'r' && one2) { lc.runUs[w - '1'] = constrain((int)v2, OFF_US, lc.cap[w - '1']); saveL(); status(); }
  else if (c == 'c' && one2) { lc.cap[w - '1'] = constrain((int)v2, OFF_US, 2000); saveL(); status(); }
  else if (c == 'e') {
    sensorWatch = !sensorWatch;
    noInterrupts(); cnt[0] = cnt[1] = 0; interrupts();
    Serial.println(sensorWatch ? ">> Sensor check ON - turn each wheel slowly by hand" : ">> Sensor check OFF");
  }
  else if (c == 'k') { lc.pulsesPerRev = max(1, (int)line.substring(1).toInt()); saveL(); status(); }
  // turret
  else if (c == 'a') aimTo(f1);
  else if (c == 'h') aimTo(0);
  else if (c == 'j') aimTo(goalDeg() + f1);
  else if (c == 'z') { noInterrupts(); sPos = sGoal = 0; interrupts(); seqLen = seqIdx = 0; oscillate = false; say(">> Turret centre set here (0 deg)"); }
  else if (c == 'w') { oscillate = false; seqDeg[0] = -lc.limitDeg; seqDeg[1] = lc.limitDeg; seqDeg[2] = 0; seqLen = 3; seqIdx = 0; }
  else if (c == 'o') { oscillate = !oscillate; seqLen = seqIdx = 0; oscDir = -1; }
  else if (c == 'l') { lc.limitDeg = constrain(f1, 1.0, 30.0); saveL(); status(); }
  else if (c == 'v') { lc.sDelayUs = constrain((int)f1, 1800, 10000); saveL(); if (stepTimerOk) stepTimer.set_frequency(1000000.0f / lc.sDelayUs); status(); }
  else if (c == 'f') { lc.sDirSign = -lc.sDirSign; saveL(); say(">> Turret direction flipped (saved)"); }
  // both
  else if (c == 'x') stopAll();
  else if (c == 's') status();
  else if (c == '?') help();
  else if (!fromNet) Serial.println("Unknown. Type ? for help.");
  stateDirty = true;
}

// ======================= NETWORK =======================
void onNetMessage(const String& topic, const String& payload) {
  if (topic == "app/hb") { appSeenAt = millis(); }
  else if (topic == "launcher/cmd") {
    appSeenAt = millis();
    // several commands can come in one message, separated by ';'
    int start = 0;
    while (start <= (int)payload.length()) {
      int end = payload.indexOf(';', start);
      if (end < 0) end = payload.length();
      handleLine(payload.substring(start, end), true);
      start = end + 1;
    }
  }
}

void onNetConnect() {
  netPublish("launcher/state", stateJson(), true);
  say(">> Launcher online.");
}

void setup() {
  loadL();
  for (int i = 0; i < 2; i++) {
    esc[i]->attach(ESC_PIN[i], 1000, 2000);
    esc[i]->writeMicroseconds(OFF_US);
    pinMode(SENS_PIN[i], INPUT_PULLUP);
  }
  attachInterrupt(digitalPinToInterrupt(SENS_PIN[0]), s0, RISING);
  attachInterrupt(digitalPinToInterrupt(SENS_PIN[1]), s1, RISING);
  pinMode(IN1, OUTPUT); pinMode(IN2, OUTPUT); pinMode(IN3, OUTPUT); pinMode(IN4, OUTPUT);
  releaseCoils();
  pusher.attach(PUSHER_PIN);
  pusher.write(lc.servoRest);
  stepTimerOk = startStepTimer();
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  randomSeed(micros() ^ analogRead(A0));
  help();
  Serial.println(stepTimerOk ? "Turret: stepping on a hardware timer" : "Turret: no free timer, stepping from loop()");
  Serial.println("Plug in 12 V for the wheels. Jog the turret to centre with j, then z.");

  netSubs[0] = "launcher/cmd"; netSubs[1] = "app/hb"; netSubCount = 2;
  netOnMessage = onNetMessage;
  netOnConnect = onNetConnect;
  netBegin("launcher");
}

void loop() {
  if (Serial.available()) handleLine(Serial.readStringUntil('\n'), false);

  wheelsService();
  stepperService();
  shootService();
  sensorCheckPrint();

  // network: every 10 ms normally, every 50 ms while the turret is stepping (keeps steps smooth)
  static unsigned long lastNet = 0;
  if (millis() - lastNet >= (stepTimerOk ? 5UL : (turretMoving() ? 50UL : 10UL))) { lastNet = millis(); netLoop(); }

  // safety: wheels started from the app stop if the app disappears
  if (wheelsFromNet && wheelsOn() && !appPresent() && shootState == 0) {
    wheelsOff();
    say("!! App went quiet for 10 s - wheels stopped for safety.");
  }

  static unsigned long lastState = 0;
  unsigned long every = (turretMoving() || wheelsOn() || shootState) ? 400 : 2000;
  if (netUp() && (stateDirty || millis() - lastState >= every)) {
    lastState = millis(); stateDirty = false;
    netPublish("launcher/state", stateJson(), true);
  }

  static unsigned long lastPrint = 0;
  if (wheelsOn() && !sensorWatch && millis() - lastPrint >= 1000) {
    lastPrint = millis();
    Serial.print("RPM1 "); Serial.print(rpm(0));
    Serial.print("   RPM2 "); Serial.println(rpm(1));
  }
}

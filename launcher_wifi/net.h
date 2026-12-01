// net.h - Wi-Fi + MQTT for the SplashShot boards.
// The SAME file lives in tray_wifi/ and launcher_wifi/ (Arduino wants each sketch's
// files in its own folder). If you change one, copy it to the other.
//
// How it talks: every board connects OUT to a free public MQTT broker on the
// internet. The app (phone or laptop browser) connects to the same broker. So the
// boards and the app never need to reach each other directly, which matters on
// AirPennNet-Device, where devices usually can't see each other.
//
// Tries plain MQTT (port 1883) first, then TLS (8883) if that fails twice.
// Wi-Fi: tries WIFI_SSID_1, then WIFI_SSID_2 (a phone hotspot backup), forever.
#pragma once
#include <WiFiS3.h>
#include <ArduinoMqttClient.h>
#include "arduino_secrets.h"

WiFiClient    netPlain;
WiFiSSLClient netTls;
MqttClient    mqPlain(netPlain);
MqttClient    mqTls(netTls);
MqttClient*   mq = &mqPlain;

String netId;                       // "tray/A", "tray/B" or "launcher"
String netRoot = TOPIC_ROOT;
void (*netOnMessage)(const String& topic, const String& payload) = nullptr;
void (*netOnConnect)() = nullptr;
const char* netSubs[6];
int netSubCount = 0;

static const char* NET_SSID[2] = {WIFI_SSID_1, WIFI_SSID_2};
static const char* NET_PASS[2] = {WIFI_PASS_1, WIFI_PASS_2};
static int  netWifiIdx = 0;
static bool netUseTls = false;
static int  netMqttFails = 0;
static unsigned long netNextWifi = 0, netNextMqtt = 0, netLastCheck = 0;
static bool netWifiCached = false;

String netMacCache, netIpCache = "0.0.0.0";

String netMacRead() {
  uint8_t m[6] = {0, 0, 0, 0, 0, 0};
  WiFi.macAddress(m);
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(b);
}

String netMac() { return netMacCache; }
String netIp() { return netIpCache; }

static void netReadIp() {
  IPAddress ip = WiFi.localIP();
  netIpCache = String(ip[0]) + "." + ip[1] + "." + ip[2] + "." + ip[3];
}

bool netWifiUp() { return netWifiCached; }
bool netUp() { return netWifiCached && mq->connected(); }

// publish to <root>/<sub>
void netPublish(const String& sub, const String& msg, bool retain = false, uint8_t qos = 0) {
  if (!netUp()) return;
  String t = netRoot + "/" + sub;
  if (mq->beginMessage(t, msg.length(), retain, qos)) {
    mq->print(msg);
    mq->endMessage();
  }
}

static void netRx(int size) {
  String topic = mq->messageTopic();
  String payload;
  payload.reserve(size + 1);
  while (mq->available()) payload += (char)mq->read();
  if (topic.startsWith(netRoot + "/")) topic = topic.substring(netRoot.length() + 1);
  if (netOnMessage) netOnMessage(topic, payload);
}

void netBegin(const String& id) {
  netId = id;
  mqPlain.onMessage(netRx);
  mqTls.onMessage(netRx);
  Serial.print("Wi-Fi MAC (register this on AirPennNet-Device): ");
  WiFi.scanNetworks();               // puts the radio in station mode so the MAC is the right one
  netMacCache = netMacRead();
  Serial.println(netMacCache);
}

// call every loop; returns quickly unless it's (re)joining Wi-Fi
void netLoop() {
  unsigned long now = millis();
  if (now - netLastCheck > 1000 || netLastCheck == 0) {   // WiFi.status() is a modem call, so not every loop
    netLastCheck = now;
    netWifiCached = (WiFi.status() == WL_CONNECTED);
  }

  if (!netWifiCached) {
    if ((long)(now - netNextWifi) < 0) return;
    const char* ssid = NET_SSID[netWifiIdx];
    if (strlen(ssid) == 0) { netWifiIdx = (netWifiIdx + 1) % 2; return; }
    Serial.print("Wi-Fi: joining \""); Serial.print(ssid); Serial.println("\" ...");
    int st = strlen(NET_PASS[netWifiIdx]) ? WiFi.begin(ssid, NET_PASS[netWifiIdx]) : WiFi.begin(ssid);
    netWifiCached = (st == WL_CONNECTED);
    netLastCheck = millis();
    if (netWifiCached) {
      for (int i = 0; i < 20 && WiFi.localIP()[0] == 0; i++) delay(250);   // wait up to 5 s for DHCP
      netReadIp();
      Serial.print("Wi-Fi: connected to "); Serial.print(ssid);
      Serial.print("  IP "); Serial.print(netIp());
      Serial.print("  signal "); Serial.print(WiFi.RSSI()); Serial.println(" dBm");
      netNextMqtt = 0;
    } else {
      Serial.print("Wi-Fi: couldn't join \""); Serial.print(ssid);
      Serial.println("\" (MAC not registered yet? wrong password? out of range?)");
      netWifiIdx = (netWifiIdx + 1) % 2;
      netNextWifi = millis() + 4000;
    }
    return;
  }

  if (!mq->connected()) {
    if ((long)(now - netNextMqtt) < 0) return;
    mq = netUseTls ? &mqTls : &mqPlain;
    int port = netUseTls ? 8883 : 1883;
    String cid = "ss-" + netId + "-" + String(random(0xFFFFFF), HEX);
    cid.replace("/", "");
    mq->setId(cid);
    mq->setKeepAliveInterval(20 * 1000L);
    mq->setConnectionTimeout(5000);
    String will = netRoot + "/" + netId + "/online";
    mq->beginWill(will, 1, true, 1);
    mq->print("0");
    mq->endWill();
    Serial.print("MQTT: connecting to "); Serial.print(MQTT_BROKER); Serial.print(":"); Serial.println(port);
    if (mq->connect(MQTT_BROKER, port)) {
      netMqttFails = 0;
      netReadIp();   // DHCP is surely done by now
      for (int i = 0; i < netSubCount; i++) mq->subscribe(netRoot + "/" + netSubs[i], 1);
      netPublish(netId + "/online", "1", true, 1);
      Serial.print("MQTT: connected. Topics under "); Serial.println(netRoot);
      if (netOnConnect) netOnConnect();
    } else {
      Serial.print("MQTT: failed (error "); Serial.print(mq->connectError()); Serial.println(")");
      if (++netMqttFails >= 2) { netUseTls = !netUseTls; netMqttFails = 0; }
      netNextMqtt = millis() + 3000;
      netLastCheck = 0;   // re-check Wi-Fi next loop
    }
    return;
  }

  mq->poll();
}

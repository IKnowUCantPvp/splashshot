// SPLASHSHOT - MAC ADDRESS FINDER (Arduino UNO R4 WiFi)
// Upload to each of the 3 boards (tray A, tray B, launcher), open the Serial Monitor
// at 9600 and copy the "REGISTER THIS" line into Penn's device portal for
// AirPennNet-Device. It also lists the Wi-Fi networks the board can see, so you can
// check AirPennNet-Device (or your hotspot) is in range.
//
// Write the MAC on a piece of tape on each board, e.g. "Tray A  F4:12:FA:..".

#include <WiFiS3.h>

String macString() {
  uint8_t m[6] = {0, 0, 0, 0, 0, 0};
  WiFi.macAddress(m);   // R4: station-mode MAC, in normal order
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(buf);
}

void setup() {
  Serial.begin(9600);
  while (!Serial && millis() < 4000) {}
  delay(500);
  if (WiFi.status() == WL_NO_MODULE) {
    Serial.println("Can't talk to the Wi-Fi chip. Is this an UNO R4 *WiFi*?");
    while (true) {}
  }
}

void loop() {
  Serial.println();
  Serial.println("Scanning Wi-Fi...");
  int n = WiFi.scanNetworks();   // also puts the radio in station mode, so the MAC below is the right one
  for (int i = 0; i < n; i++) {
    Serial.print("  "); Serial.print(WiFi.SSID(i));
    Serial.print("   ("); Serial.print(WiFi.RSSI(i)); Serial.println(" dBm)");
  }
  if (n <= 0) Serial.println("  (no networks found)");

  String mac = macString();
  Serial.println();
  Serial.println("=============================================");
  Serial.print  ("  REGISTER THIS MAC:  "); Serial.println(mac);
  Serial.println("  (colons, not dashes - that's what Penn's portal wants)");
  Serial.println("=============================================");
  delay(10000);
}

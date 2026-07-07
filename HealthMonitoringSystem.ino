// LCD I2C
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
LiquidCrystal_I2C lcd(0x27, 16, 2);

// WiFi configuration
#include <WiFiS3.h>
char ssid[] = "HealthMonitoring";
char pass[] = "12345678";
WiFiClient wifiClient;

// MQTT Configuration
#include <ArduinoMqttClient.h>
#include <ArduinoJson.h>
MqttClient mqttClient(wifiClient);
const char broker[] = "192.168.4.2";
int port = 1883;
const char MQTT_TOPIC_RESULT[] = "vitals/result";

// LED Configuration
const int RED_LED = 2;
const int YELLOW_LED = 3;
const int GREEN_LED = 4;


// System State
enum SystemState{
  STATE_BOOTING,
  STATE_READY,
  STATE_MONITORING
};

// Status Variables
SystemState currentState;
int previousState = -1;

int lastHeartRate = -1;
int lastConfidence = -1;
char lastStatus[24] = "NONE";
unsigned long lastResultTime = 0;
const unsigned long RESULT_TIMEOUT = 10000;

// Buffer to accumulate incoming Serial characters into a command line
String serialBuffer = "";

void setup() {
  // put your setup code here, to run once:
  // Configuring serial baud rate
  Serial.begin(9600);

  // Configuring LEDs as output
  pinMode(RED_LED, OUTPUT);
  pinMode(YELLOW_LED, OUTPUT);
  pinMode(GREEN_LED, OUTPUT);

  runSelfTest();

  // Starting WiFi and MQTT Connection
  initWiFi();
  initMQTT();

  currentState = STATE_READY;
  setLeds(true, false, false);
  Serial.println("System ready. Waiting for START button...");
}

// Self-test sequence at boot
void runSelfTest(){
  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("System Booting..");
  delay(500);

  // LED test
  setLeds(true, false, false);
  delay(300);
  setLeds(false, true, false);
  delay(300);
  setLeds(false, false, true);
  delay(300);
  setLeds(false, false, false);

  lcd.setCursor(0, 1);
  lcd.print("Self-test OK    ");
  delay(1000);
}

// Reading incoming Serial commands from Python
String checkSerialCommand(){
  while(Serial.available() > 0){
    char c = Serial.read();
    if(c == '\n'){
      String command = serialBuffer;
      command.trim();
      serialBuffer = "";
      return command;
    }
    else{
      serialBuffer += c;
    }
  }
  return "";
}

// Ready - Waiting for START button press
void handleReadyState(){
  String command = checkSerialCommand();
  if(command == "START_MONITORING"){
    lastResultTime = millis();
    currentState = STATE_MONITORING;
    setLeds(false, true, false);
  }
}

// Monitoring - Listening for MQTT results
void handleMonitoringState() {
  ensureMqttConnected();
  mqttClient.poll();

  String command = checkSerialCommand();
  if(command == "STOP_MONITORING"){
    setLeds(true, false, false);
    lastHeartRate = -1;
    lastConfidence = -1;
    strcpy(lastStatus, "NONE");
    currentState = STATE_READY;
  }
}

// LCD display - clear the screen when the state actually changes to avoid flicker
void displayInfo(){
  if(currentState != previousState){
    lcd.clear();
    previousState = currentState;
  }
  lcd.setCursor(0, 0);

  if (currentState == STATE_READY) {
    lcd.print("System Ready    ");
    lcd.setCursor(0, 1);
    lcd.print("Say: Start      ");
  }
  else if (currentState == STATE_MONITORING) {
    char line1[17];
    char line2[17];

    if (lastHeartRate >= 0) {
      snprintf(line1, sizeof(line1), "HR: %d BPM     ", lastHeartRate);
    } else {
      snprintf(line1, sizeof(line1), "HR: -- BPM     ");
    }
    lcd.print(line1);

    lcd.setCursor(0, 1);
    if (millis() - lastResultTime > RESULT_TIMEOUT) {
      snprintf(line2, sizeof(line2), "No Data...      ");
    } else {
      snprintf(line2, sizeof(line2), "%-16s", lastStatus);
    }
    lcd.print(line2);
  }
}

// MQTT Message Callback
void onMqttMessage(int messageSize){
  String payload = "";
  while(mqttClient.available()){
    payload += (char)mqttClient.read();
  }

  StaticJsonDocument<256> doc;
  DeserializationError error = deserializeJson(doc, payload);

  if(error){
    Serial.print("JSON parse failed: ");
    Serial.println(error.c_str());
    return;
  }

  if(doc.containsKey("heartRate")){
    lastHeartRate = (int)doc["heartRate"];
  }

  if (doc.containsKey("status")) {
    const char* statusValue = doc["status"];
    strncpy(lastStatus, statusValue, sizeof(lastStatus) - 1);
    lastStatus[sizeof(lastStatus) - 1] = '\0';
  }

  if (doc.containsKey("confidence")) {
    lastConfidence = (int)doc["confidence"];
  }

  lastResultTime = millis();
  updateLED();
}

// Update LED
void updateLED(){
  if(strcmp(lastStatus, "NORMAL") == 0){
    setLeds(true, false, false);
  }
  else if(strcmp(lastStatus, "ELEVATED") == 0 || strcmp(lastStatus, "LOW") == 0
          || strcmp(lastStatus, "REPOSITION_REQUIRED") == 0){
    setLeds(false, true, false);
  }
  else if(strcmp(lastStatus, "HIGH_RISK") == 0 || strcmp(lastStatus, "FACE_NOT_FOUND") == 0){
    setLeds(false, false, true);
  }
  else{
    setLeds(false, false, false);
  }
}

// Turning LEDs
void setLeds(bool green, bool yellow, bool red){
  digitalWrite(GREEN_LED, green ? HIGH : LOW);
  digitalWrite(YELLOW_LED, yellow ? HIGH : LOW);
  digitalWrite(RED_LED, red ? HIGH : LOW);
}

// WiFi Helper
void initWiFi(){
  Serial.println("Starting Access Point...");

  int status = WiFi.beginAP(ssid, pass);
  if(status != WL_AP_LISTENING){
    Serial.println("Failed to start Access Point");
    while(1);
  }

  delay(2000);

  Serial.println("Access Point started. Arduino IP: ");
  Serial.println(WiFi.localIP());

  Serial.println("Waiting for a device (laptop) to connect...");
  while (WiFi.status() != WL_AP_CONNECTED) {
    delay(500);
  }
  Serial.println("Device connected to Access Point");
}

// MQTT Helper
void initMQTT(){
  mqttClient.onMessage(onMqttMessage);

  if (mqttClient.connect(broker, port)) {
    Serial.println("MQTT Connected");
    mqttClient.subscribe(MQTT_TOPIC_RESULT);
  } else {
    Serial.println("MQTT Connection Failed. Will retry in monitoring state.");
  }
}

// Checking MQTT Connection
void ensureMqttConnected(){
  if (WiFi.status() != WL_AP_LISTENING && WiFi.status() != WL_AP_CONNECTED) {
    Serial.println("Access Point stopped unexpectedly, restarting...");
    initWiFi();
    return;
  }

  if(!mqttClient.connected()){
    if(mqttClient.connect(broker, port)){
      mqttClient.subscribe(MQTT_TOPIC_RESULT);
    }
  }
}
void loop() {
  // put your main code here, to run repeatedly:
  switch(currentState){
    case STATE_READY:
       handleReadyState();
       break;

    case STATE_MONITORING:
       handleMonitoringState();
       break;

    default:
       break;
  }
  displayInfo();
}

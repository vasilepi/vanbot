#include <WiFi.h>
#include <HTTPClient.h> // NEW: The Silver Bullet for Syncing
#include <WiFiClientSecure.h> // NEW: Allows encrypted HTTPS connections!
#include "Adafruit_MQTT.h"
#include "Adafruit_MQTT_Client.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP32Servo.h> // ESP32 specific servo library
#include <Preferences.h>

#include "secrets.h"
// =======================================================
//   1. SECRETS & CREDENTIALS (FILL THESE IN!)
// =======================================================

#define AIO_SERVER      "io.adafruit.com"
#define AIO_SERVERPORT  1883

// Create WiFi and MQTT instances
WiFiClient client;
Adafruit_MQTT_Client mqtt(&client, AIO_SERVER, AIO_SERVERPORT, AIO_USERNAME, AIO_KEY);

// The Subscriber
Adafruit_MQTT_Subscribe droidCommand = Adafruit_MQTT_Subscribe(&mqtt, AIO_USERNAME "/feeds/vanbot-msg");


// =======================================================
//   2. HARDWARE PINS & OBJECTS
// =======================================================
#define BATTERY_PIN D0 
#define CHARGE_PIN D1
#define SDA_PIN D2
#define SCL_PIN D3
#define SERVO_PIN D4
#define BUTTON_PIN D6

Adafruit_SSD1306 display(128, 64, &Wire, -1);
Preferences preferences;

Servo headServo;

// =======================================================
//   3. BITMAPS & IMAGES
// =======================================================



// =======================================================
//   4. SYSTEM VARIABLES
// =======================================================
String inboxMessage = "";
// --- Battery ---
int displayedPercentage = -1;
unsigned long lastBatteryCheck = 0;
bool isCharging = false;
float currentVoltage = 0.0;
float filteredVoltage = 0.0;            // motor voltage spikes
unsigned long lastPercentageChange = 0; // Timer for the Damping Engine
const int PERCENT_DROP_DELAY = 15000;   // Drop max 1% every 15 seconds


unsigned long unplugRecoveryTime = 0;

// --- Servo ---
int globalServoSpeed = 11; // HIGHER = SLOWER
int centerAngle = 98;
int currentAngle = 90;
unsigned long lastMoveTime = 0;
int nextMoveDelay = 2000;

// --- Face/State ---
enum DroidState { FACE_IDLE, SHOWING_TEXT, SHOWING_IMAGE, SLEEPING, FAKE_SLEEP};
DroidState currentState = FACE_IDLE;
unsigned long stateTimer = 0;
const int TEXT_DURATION = 4000;
const int IMAGE_DURATION = 5000;
unsigned long lastAnimationTime = 0;
int nextAnimationDelay = 3000;
int currentEyeOffset = 0;
enum Emotion { NEUTRAL, HAPPY, SAD, ANGRY, DEAD, WINK_LEFT, WINK_RIGHT, SURPRISED, LOVE, SUSPICIOUS, DIZZY, TIRED };
Emotion currentEmotion = NEUTRAL;

// --- Function Prototypes ---
void drawFaceWithOverlay(int eyeOffsetX, int eyeOffsetY, Emotion emotion, int zoom = 0, int tearOffset = 0);
void drawEyesGeometry(int eyeOffsetX, int eyeOffsetY, Emotion emotion, int zoom = 0, int tearOffset = 0);

// --- Network State ---
bool lastWifiState = false;
unsigned long lastMqttRetry = 0;
unsigned long wakeUpTime = 0; 
int currentNetworkIndex = 0;          
unsigned long lastWifiAttemptTime = 0; 
bool pendingWifiAnimation = false; 

bool needsHttpSync = false;          // Queues the HTTP Fetch
unsigned long wifiConnectedTime = 0; // Timer for internet stability



// --- Personality & Memory ---
bool hasUnreadMessage = false;
unsigned long messageReceivedTime = 0;
bool justReadMessage = false;
unsigned long messageReadTime = 0;
bool needsDizzy = false; 

const unsigned long UNREAD_ANGRY_TIMEOUT = 30000; // 30 seconds until it gets mad!
const unsigned long POST_READ_TIMEOUT = 5000;    // 10 seconds of happy/love after reading

// =======================================================
//                       SETUP
// =======================================================
void enterSoftwareSleep() {
  if (currentState == SLEEPING) return;
  currentState = SLEEPING;
  
  // 1. Goodbye Animation
  display.clearDisplay();
  display.setCursor(20, 25);
  display.setTextSize(2);
  display.print("Zzz...");
  display.display();
  delay(2000);

  // 2. Turn off the power hogs!
  display.ssd1306_command(SSD1306_DISPLAYOFF); 
  
  // Kill the electrical noise!
  headServo.detach(); 
  pinMode(SERVO_PIN, OUTPUT);
  digitalWrite(SERVO_PIN, LOW); 
  
  WiFi.disconnect(true); 
  WiFi.mode(WIFI_OFF);
}

void attemptWakeUp() {
  if (currentState == SLEEPING) {
    WiFi.mode(WIFI_STA);
    // Try the current network in the list
    WiFi.begin(wifiNetworks[currentNetworkIndex][0], wifiNetworks[currentNetworkIndex][1]); 
    lastWifiAttemptTime = millis(); // Start the 10-second failover clock
    
    headServo.attach(SERVO_PIN, 500, 2400);
    headServo.write(currentAngle); 
  }
  
  display.ssd1306_command(SSD1306_DISPLAYON); 

  if (random(1, 100) <= 50) {
    display.clearDisplay();
    drawEyesGeometry(0, 0, TIRED); 
    display.display();
    delay(1500); 
    
    display.clearDisplay();
    display.fillRoundRect(14, 30, 36, 4, 2, WHITE);
    display.fillRoundRect(78, 30, 36, 4, 2, WHITE);
    display.display();
    
    currentState = FAKE_SLEEP; 
    return; 
  } 
  
  currentState = FACE_IDLE; 
  
  wakeUpAnimation();

  int wakeUpSpeed = 30; 
  if (centerAngle > currentAngle) {
    for (int i = currentAngle; i <= centerAngle; i += 2) { headServo.write(i); delay(wakeUpSpeed); }
  } else {
    for (int i = currentAngle; i >= centerAngle; i -= 2) { headServo.write(i); delay(wakeUpSpeed); }
  }
  currentAngle = centerAngle;
  
  resetToNormalFace();
  wakeUpTime = millis(); 
}

void checkButton() {
  static unsigned long lastPressTime = 0;
  static unsigned long lastReleaseTime = 0;
  static int clickCount = 0;
  static bool isPressed = false;
  static bool longPressHandled = false;

  bool buttonActive = (digitalRead(BUTTON_PIN) == LOW);

  // --- WAKE UP OVERRIDE ---
  if (currentState == SLEEPING) {
    if (buttonActive) { attemptWakeUp(); delay(500); }
    return; 
  }

  // --- FAKE SLEEP OVERRIDE ---
  if (currentState == FAKE_SLEEP) {
    if (buttonActive) {
      display.ssd1306_command(SSD1306_DISPLAYON);
      currentState = FACE_IDLE;
      resetToNormalFace();
      snappyMove(centerAngle); 
      delay(500);
      wakeUpTime = millis(); 
    }
    return; 
  }

  // 1. Detect Press
  if (buttonActive && !isPressed) { 
    if (millis() - lastReleaseTime > 50) { 
      isPressed = true;
      longPressHandled = false;
      lastPressTime = millis();
    }
  } 
  // 2. Detect Long Hold (2 Seconds) -> SLEEP MODE
  if (isPressed && !longPressHandled && (millis() - lastPressTime > 2000)) {
    longPressHandled = true;
    enterSoftwareSleep(); 
  }
  // 3. Detect Release
  else if (!buttonActive && isPressed) { 
    if (millis() - lastPressTime > 50) { 
      isPressed = false;
      if (!longPressHandled) clickCount++; 
      lastReleaseTime = millis();
    }
  }

  // 4. Process Standard Clicks
  if (clickCount > 0 && !isPressed && (millis() - lastReleaseTime > 300)) {
    if (clickCount == 1) singleClickEvent();
    else if (clickCount >= 2) doubleClickEvent();
    clickCount = 0; 
  }
}

void setup() {
  Serial.begin(115200);

  // BOOT MEMORY
  preferences.begin("droid", false);
  inboxMessage = preferences.getString("msg", ""); // Load last saved text!
  
  pinMode(CHARGE_PIN, INPUT);

// 1. Boot Wi-Fi (NON-BLOCKING)
  Serial.println("Starting WiFi in background...");
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true); // ESP32 micro-drops
  
  // Start trying the first network on the list
  WiFi.begin(wifiNetworks[currentNetworkIndex][0], wifiNetworks[currentNetworkIndex][1]);
  lastWifiAttemptTime = millis();
  
  // 2. Setup MQTT Subscription
  mqtt.subscribe(&droidCommand);

// 3. NOW Boot I2C & Screen (Power is stable now)
  Wire.begin(SDA_PIN, SCL_PIN);
  
  Serial.println("Searching for OLED at 0x3C...");
  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("Failed at 0x3C. Trying 0x3D...");
    
    if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3D)) {
      Serial.println("CRITICAL HARDWARE ERROR: No OLED found!");
      Serial.println("1. Check if VCC and GND are swapped on the new screen.");
      Serial.println("2. Check if SDA and SCL wires are loose.");
      Serial.println("Halting system...");
      for(;;); // Now we know exactly WHY it stopped!
    } else {
      Serial.println("SUCCESS: Screen found at 0x3D!");
    }
  } else {
    Serial.println("SUCCESS: Screen found at 0x3C!");
  }

  display.setTextColor(WHITE);
  display.setTextWrap(true);

  // 4. Boot Servo
  headServo.attach(SERVO_PIN, 500, 2400);
  currentAngle = centerAngle; 
  headServo.write(currentAngle);
  
  // 5. Boot Button & Random Seed
  pinMode(BUTTON_PIN, INPUT_PULLUP); // THE NEW RAW HARDWARE BOOT
  randomSeed(analogRead(A0));
  // 6. Baseline Battery
  updateBatteryStats();

  // Wake up!
  resetToNormalFace();
}
// =======================================================
//                        LOOP
// =======================================================
void loop() {
  unsigned long currentMillis = millis();

  // 1. Hardware Button Tick
  checkButton();

  // 2. Battery Dashboard Update
  int batteryCheckSpeed = (currentState == SLEEPING) ? 5000 : 1000; 
  if (currentMillis - lastBatteryCheck >= batteryCheckSpeed) {
    updateBatteryStats();
    lastBatteryCheck = currentMillis;
  }

  // --- OVERRIDE: STOP READING THE LOOP IF ASLEEP OR FAKE SLEEPING ---
  if (currentState == SLEEPING || currentState == FAKE_SLEEP) return; 

  // 3. Wi-Fi State Engine
  bool currentWifiState = (WiFi.status() == WL_CONNECTED);
  
  if (!currentWifiState) {
    if (currentMillis - lastWifiAttemptTime > 10000) {
      currentNetworkIndex++;
      if (currentNetworkIndex >= NUM_NETWORKS) currentNetworkIndex = 0; 
      WiFi.disconnect(); 
      WiFi.begin(wifiNetworks[currentNetworkIndex][0], wifiNetworks[currentNetworkIndex][1]);
      lastWifiAttemptTime = currentMillis; 
    }
  } else {
    lastWifiAttemptTime = currentMillis; 
  }
  
 // --- SYNC ---
  // The exact moment Wi-Fi connects, fetch the missed message via HTTP!
  if (currentWifiState && !lastWifiState) {
    pendingWifiAnimation = true; 
    
    Serial.println("WiFi Connected! Fetching missed messages via HTTP...");
    HTTPClient http;
    // Build the Adafruit IO REST API URL
    String url = String("https://") + AIO_SERVER + "/api/v2/" + AIO_USERNAME + "/feeds/vanbot-msg";
    http.begin(url);
    http.addHeader("X-AIO-Key", AIO_KEY); 
    
    int httpCode = http.GET();
    if (httpCode > 0) {
      String serverData = http.getString();
      Serial.print("Raw Server Data: ");
      Serial.println(serverData);
      
      // Look for "last_value" inside the feed profile!
      int valueKey = serverData.indexOf("\"last_value\"");
      if (valueKey != -1) {
        int colonPos = serverData.indexOf(":", valueKey);
        int quoteStart = serverData.indexOf("\"", colonPos);
        int quoteEnd = serverData.indexOf("\"", quoteStart + 1);
        
        String cleanMessage = serverData.substring(quoteStart + 1, quoteEnd);
        
        Serial.print("Clean Message: ");
        Serial.println(cleanMessage);
        
        // Feed ONLY the snipped text directly into the brain!
        executeCloudCommand(cleanMessage); 
      } else {
        Serial.println("Could not find last_value in the data.");
      }
      
    } else {
      Serial.println("HTTP Sync Failed.");
    }
    http.end();
  }
  lastWifiState = currentWifiState;

  // Play the queued Wi-Fi animation ONLY after 5 seconds of being awake
  if (pendingWifiAnimation && (millis() - wakeUpTime > 5000)) {
    snappyMove(centerAngle); 
    playWifiConnectedAnimation();
    pendingWifiAnimation = false; 
  }

  // 4. Cloud Connection & LIVE Commands
  if (currentWifiState) {
    // Standard, simple connect. No state machine needed!
    if (!mqtt.connected() && (millis() - lastMqttRetry > 5000)) {
      Serial.print("Attempting MQTT connection... ");
      if (mqtt.connect() == 0) Serial.println("Connected!");
      else mqtt.disconnect();
      lastMqttRetry = millis();
    }

    Adafruit_MQTT_Subscribe *subscription;
    while ((subscription = mqtt.readSubscription(20))) {
      if (subscription == &droidCommand) {
        String command = (char *)droidCommand.lastread;
        executeCloudCommand(command);
      }
    }
  }

  // 5. Servo Personality Engine
  if (currentMillis - lastMoveTime >= nextMoveDelay) {
    updateServoPersonality();
  }

  // 6. OLED Face State Machine
  if (currentState == SHOWING_TEXT && (millis() - stateTimer >= TEXT_DURATION)) {
    resetToNormalFace(); 
  } 
  else if (currentState == SHOWING_IMAGE && (millis() - stateTimer >= IMAGE_DURATION)) {
    resetToNormalFace();
  } 
  else if (currentState == FACE_IDLE) {
    updateFaceAnimations(millis());
  }
}

// =======================================================
//                 BATTERY ENGINE
// =======================================================
float getStableVoltage() {
  long totalRaw = 0;
  for(int i = 0; i < 50; i++) {
    totalRaw += analogRead(BATTERY_PIN);
    checkButton(); // Keep listening while reading battery!
    delay(2);
  }
  float avgRaw = totalRaw / 50.0;
  return ((avgRaw / 4095.0) * 3.3) * 2.51; 
}
void updateBatteryStats() {
  bool currentlyCharging = (digitalRead(CHARGE_PIN) == HIGH);
  
  // --- AUTO-WAKE ON PLUG ---
  if (currentState == SLEEPING && currentlyCharging && !isCharging) {
    attemptWakeUp();
  }

  // --- SAFETY: UNPLUG TIMER ---
  if (!currentlyCharging && isCharging) {
    unplugRecoveryTime = millis(); 
  }
  else if (currentlyCharging && !isCharging && currentState != SLEEPING) {
    snappyMove(centerAngle); 
  }
  
  isCharging = currentlyCharging; 
  float rawVoltage = getStableVoltage();
  
  // 1. EXPONENTIAL MOVING AVERAGE (Smooths out motor spikes!)
  if (filteredVoltage == 0.0) filteredVoltage = rawVoltage; // First boot
  else filteredVoltage = (filteredVoltage * 0.8) + (rawVoltage * 0.2);
  
  currentVoltage = filteredVoltage; // DevHUD
  
  // 2. LIPO CURVE
  int v = currentVoltage * 100; 
  int targetPercentage;
  
  if (v >= 415) targetPercentage = 100;
  else if (v >= 400) targetPercentage = map(v, 400, 415, 80, 100);
  else if (v >= 385) targetPercentage = map(v, 385, 400, 60, 80);
  else if (v >= 370) targetPercentage = map(v, 370, 385, 30, 60);
  else if (v >= 360) targetPercentage = map(v, 360, 370, 15, 30);
  else if (v >= 345) targetPercentage = map(v, 345, 360, 5, 15);
  else if (v >= 330) targetPercentage = map(v, 330, 345, 0, 5);
  else targetPercentage = 0;

  if (targetPercentage < 0) targetPercentage = 0;
  if (targetPercentage > 100) targetPercentage = 100;

  // 3. IPHONE DAMPING ENGINE
  if (displayedPercentage == -1) {
    displayedPercentage = targetPercentage; // Trust it on the very first boot
  } else {
    if (isCharging) {
      // If charging, allow it to slowly tick UP towards target (1% every 5s)
      if (targetPercentage > displayedPercentage && millis() - lastPercentageChange > 5000) {
        displayedPercentage++;
        lastPercentageChange = millis();
      }
    } else {
      // If discharging, NEVER let it go up.
      // Prevent sudden cliff drops: only allow a 1% drop every 15 seconds!
      if (targetPercentage < displayedPercentage && millis() - lastPercentageChange > PERCENT_DROP_DELAY) {
        displayedPercentage--;
        lastPercentageChange = millis();
      }
    }
  }
  
  // --- AUTO-SLEEP (5%) ---
  if (displayedPercentage <= 5 && !isCharging && currentState != SLEEPING) {
    enterSoftwareSleep(); 
  }

  if(currentState == FACE_IDLE) {
    drawFaceWithOverlay(currentEyeOffset, 0, currentEmotion);
  }
}
// =======================================================
//                 SERVO ENGINE
// =======================================================
void snappyMove(int targetAngle) {
  if (targetAngle == currentAngle) return; 

  int distance = abs(targetAngle - currentAngle);
  int currentSpeed = (displayedPercentage < 20 && !isCharging) ? (globalServoSpeed * 2) : globalServoSpeed;

  // DIZZY REFLEX: If moving more than 60 degrees at normal speed!
  if (distance > 80 && currentSpeed <= 14) {
    needsDizzy = true; 
  }

  if (targetAngle > currentAngle) {
    for (int i = currentAngle; i <= targetAngle; i += 2) { 
      headServo.write(i); delay(currentSpeed); 
    }
  } else {
    for (int i = currentAngle; i >= targetAngle; i -= 2) { 
      headServo.write(i); delay(currentSpeed);
    }
  }
  headServo.write(targetAngle);
  currentAngle = targetAngle; 
}

void updateServoPersonality() {
  if (isCharging || currentState != FACE_IDLE) {
    lastMoveTime = millis(); 
    return; 
  }
  
  // THE UNPLUG SAFETY: Wait 3000ms after unplugging before moving!
  if (millis() - unplugRecoveryTime < 3000) {
    lastMoveTime = millis();
    return;
  }

  int randomAngle;
  do { randomAngle = random(30, 151); } while (abs(randomAngle - currentAngle) < 45);
  snappyMove(randomAngle);

  if (random(1, 100) <= 70) { 
    delay(100);
    int twitchAngle = currentAngle + random(-15, 16);
    if(twitchAngle < 30) twitchAngle = 30;
    if(twitchAngle > 150) twitchAngle = 150;
    snappyMove(twitchAngle);
  }

  int mood = random(1, 100);
  if (mood <= 5) nextMoveDelay = random(40000, 60000);
  else if (mood <= 40) nextMoveDelay = random(500, 1500);
  else nextMoveDelay = random(7000, 20000);
  
  lastMoveTime = millis(); 
}
// =======================================================
//                 FACE ANIMATIONS
// =======================================================

void playFreaky67Routine() {
  for(int cycle = 0; cycle < 2; cycle++) {
    
    // PHASE 1: BIG 67
    display.clearDisplay();
    display.setTextSize(5);
    display.setCursor(20, 15);
    display.print("6 7");
    display.display();
    delay(1500);

    // PHASE 2: TONGUE ONLY (Eyes stay locked in center)
    for(int f = 0; f < 8; f++) {
      display.clearDisplay();
      display.setTextSize(1);
      display.setCursor(0, 0);  display.print("6767676767676767676767");
      display.setCursor(0, 56); display.print("6767676767676767676767");

      // Eyes Neutral
      display.fillRoundRect(14, 19, 36, 26, 10, WHITE); 
      display.fillCircle(32, 32, 10, BLACK); 
      display.fillRoundRect(78, 19, 36, 26, 10, WHITE); 
      display.fillCircle(96, 32, 10, BLACK); 

      // Tongue Flapping
      int tongueX = (f % 2 == 0) ? -6 : 6;
      display.drawRoundRect(44, 42, 40, 12, 4, WHITE); 
      display.fillRoundRect(58 + tongueX, 46, 12, 8, 4, WHITE); 
      
      display.display();
      delay(150);
    }

    // PHASE 3: EYES ONLY (No mouth drawn at all)
    for(int f = 0; f < 8; f++) {
      display.clearDisplay();
      display.setTextSize(1);
      display.setCursor(0, 0);  display.print("6767676767676767676767");
      display.setCursor(0, 56); display.print("6767676767676767676767");

      // Eyes Flailing
      int leftEyeY = (f % 2 == 0) ? -8 : 8;
      int rightEyeY = (f % 2 == 0) ? 8 : -8;
      display.fillRoundRect(14, 19 + leftEyeY, 36, 26, 10, WHITE); 
      display.fillCircle(32, 32 + leftEyeY, 10, BLACK); 
      display.fillRoundRect(78, 19 + rightEyeY, 36, 26, 10, WHITE); 
      display.fillCircle(96, 32 + rightEyeY, 10, BLACK); 
      
      
      display.display();
      delay(150);
    }

    // PHASE 4: TOTAL CHAOS 
    for(int f = 0; f < 12; f++) {
      display.clearDisplay();
      display.setTextSize(1);
      display.setCursor(0, 0);  display.print("6767676767676767676767");
      display.setCursor(0, 56); display.print("6767676767676767676767");

      int leftEyeY = (f % 2 == 0) ? -8 : 8;
      int rightEyeY = (f % 2 == 0) ? 8 : -8;
      int tongueX = (f % 2 == 0) ? -6 : 6;

      display.fillRoundRect(14, 19 + leftEyeY, 36, 26, 10, WHITE); 
      display.fillCircle(32, 32 + leftEyeY, 10, BLACK); 
      display.fillRoundRect(78, 19 + rightEyeY, 36, 26, 10, WHITE); 
      display.fillCircle(96, 32 + rightEyeY, 10, BLACK); 

      display.drawRoundRect(44, 42, 40, 12, 4, WHITE); 
      display.fillRoundRect(58 + tongueX, 46, 12, 8, 4, WHITE); 
      
      display.display();
      delay(150); 
    }
  }
  resetToNormalFace();
}

void playAngryAnimation() {
    drawFaceWithOverlay(0, 0, ANGRY); if(!smartDelay(1000)) return;
    drawFaceWithOverlay(3, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(5, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(7, 0, ANGRY); if(!smartDelay(500)) return;
    drawFaceWithOverlay(5, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(3, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(0, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(-3, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(-5, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(-7, 0, ANGRY); if(!smartDelay(500)) return;
    drawFaceWithOverlay(-5, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(-3, 0, ANGRY); if(!smartDelay(100)) return;
    drawFaceWithOverlay(0, 0, ANGRY); if(!smartDelay(500)) return;
    
    // --- THE RAGE PULSE ---
    for (int i = 0; i < 5; i++) {
        drawFaceWithOverlay(0, 0, ANGRY, 2); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, ANGRY, 4); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, ANGRY, 2); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, ANGRY, 0); if(!smartDelay(60)) return;
    }
}

void wakeUpAnimation() {
    drawFaceWithOverlay(0, 0, TIRED); smartDelay(1000);
    blinkEyes(); smartDelay(200);
    drawFaceWithOverlay(0, 0, TIRED, 4); smartDelay(500);
    drawFaceWithOverlay(0, 0, TIRED, 0); smartDelay(500);
}

void msgReceivedAnimation() {
    drawFaceWithOverlay(0, 0, SURPRISED); 
    if(!smartDelay(500)) return;

    for (int i = 0; i < 5; i++) {
        drawFaceWithOverlay(0, 0, SURPRISED, 2); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, SURPRISED, 4); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, SURPRISED, 2); if(!smartDelay(60)) return;
        drawFaceWithOverlay(0, 0, SURPRISED, 0); if(!smartDelay(60)) return;
    }
    display.setTextSize(1);
    display.setTextColor(WHITE);
    display.setCursor(4, 0);
    display.clearDisplay();
    display.println("VEA EXEIS MHNYMA RE!");
    display.display();
    smartDelay(2000);
}

void cryAnimation() {
    drawFaceWithOverlay(0, 0, SAD); 
    if(!smartDelay(800)) return;

    for (int drop = 0; drop <= 20; drop += 2) {
        drawFaceWithOverlay(0, 0, SAD, 0, drop); 
        if(!smartDelay(40)) return; 
    }
    blinkEyes(); 
    drawFaceWithOverlay(0, 0, NEUTRAL); 
}

// delay that keeps the ears AND the Wi-Fi open!
bool smartDelay(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    checkButton(); // Listen to the physical button
    
    // Abort animation if a click happens!
    if (currentState != FACE_IDLE) return false; 

    // THE FIX: Listen to the network while animating!
    if (WiFi.status() == WL_CONNECTED && mqtt.connected()) {
      Adafruit_MQTT_Subscribe *sub;
      // Use a tiny 10ms timeout so it doesn't stutter the animation
      while ((sub = mqtt.readSubscription(10))) { 
        if (sub == &droidCommand) {
          Serial.println("MESSAGE CAUGHT DURING ANIMATION!");
          String command = (char *)droidCommand.lastread;
          executeCloudCommand(command);
          return false; // Abort the current animation to react to the message!
        }
      }
    }
    yield();
  }
  return true;
}

void updateFaceAnimations(unsigned long currentMillis) {
  if (displayedPercentage < 20 && !isCharging) {
    currentEmotion = TIRED;
    drawFaceWithOverlay(0, 0, TIRED);
    lastAnimationTime = currentMillis; 
    return;
  }

  if (currentMillis - lastAnimationTime >= nextAnimationDelay) {
    
    if (needsDizzy) {
      playDizzyAnimation();
      needsDizzy = false;
      lastAnimationTime = millis();
      nextAnimationDelay = 2000;
      return;
    }

    if (hasUnreadMessage) {
      if (currentMillis - messageReceivedTime > UNREAD_ANGRY_TIMEOUT) {
        // Randomly choose between throwing a tantrum or crying!
        if (random(0, 2) == 0) cryAnimation();
        else playAngryAnimation();
        
        lastAnimationTime = millis();
        nextAnimationDelay = 3000;
        return;
      }
    }

    if (justReadMessage) {
      if (currentMillis - messageReadTime < POST_READ_TIMEOUT) {
        currentEmotion = (random(0, 2) == 0) ? HAPPY : LOVE;
        blinkEyes();
        drawFaceWithOverlay(0, 0, currentEmotion);
        lastAnimationTime = millis();
        nextAnimationDelay = 3000;
        return;
      } else {
        justReadMessage = false; 
      }
    }

    int roll = random(1, 100);
    if (displayedPercentage < 30 && !isCharging && roll <= 60) {
      currentEmotion = DEAD;
      drawFaceWithOverlay(0, 0, DEAD);
    } 
    else {
      int pick = random(0, 4);
      if (pick == 0) { currentEmotion = NEUTRAL; blinkEyes(); drawFaceWithOverlay(0, 0, NEUTRAL); }
      else if (pick == 1) { currentEmotion = HAPPY; blinkEyes(); drawFaceWithOverlay(0, 0, HAPPY); }
      else if (pick == 2) { currentEmotion = NEUTRAL; blinkEyes(); playWinkAnimation(); }
      else if (pick == 3) { currentEmotion = SUSPICIOUS; blinkEyes(); drawFaceWithOverlay(12, 0, SUSPICIOUS); }
    }

    lastAnimationTime = millis();
    nextAnimationDelay = random(10000, 18000); 
  }
}

// Draws the face AND the battery icon at the same time
void drawFaceWithOverlay(int eyeOffsetX, int eyeOffsetY, Emotion emotion, int zoom, int tearOffset) {
  display.clearDisplay();
  drawEyesGeometry(eyeOffsetX, eyeOffsetY, emotion, zoom, tearOffset);
  // drawDebugHUD(); 
  display.display();
}

void drawEyesGeometry(int eyeOffsetX, int eyeOffsetY, Emotion emotion, int zoom, int tearOffset) {
  if (emotion == DEAD) {
    for(int i=-1; i<=1; i++) {
      display.drawLine(18+i, 20, 46+i, 44, WHITE); display.drawLine(46+i, 20, 18+i, 44, WHITE);
      display.drawLine(82+i, 20, 110+i, 44, WHITE); display.drawLine(110+i, 20, 82+i, 44, WHITE);
    }
  } 
  else if (emotion == SURPRISED) {
    display.fillRoundRect(14 - zoom, 10 - zoom, 36 + (zoom * 2), 44 + (zoom * 2), 15, WHITE);
    display.fillRoundRect(78 - zoom, 10 - zoom, 36 + (zoom * 2), 44 + (zoom * 2), 15, WHITE);
    display.fillCircle(32, 32, 3 + (zoom / 2), BLACK); 
    display.fillCircle(96, 32, 3 + (zoom / 2), BLACK);
  }
  else if (emotion == LOVE) {
    display.fillCircle(24, 25, 10, WHITE); display.fillCircle(40, 25, 10, WHITE);
    display.fillTriangle(14, 25, 50, 25, 32, 45, WHITE);
    display.fillCircle(88, 25, 10, WHITE); display.fillCircle(104, 25, 10, WHITE);
    display.fillTriangle(78, 25, 114, 25, 96, 45, WHITE);
  }
  else if (emotion == SUSPICIOUS) {
    display.fillRoundRect(14, 26, 36, 12, 4, WHITE); display.fillRoundRect(78, 26, 36, 12, 4, WHITE);
    display.fillCircle(32 + eyeOffsetX, 32, 5, BLACK); display.fillCircle(96 + eyeOffsetX, 32, 5, BLACK);
  }
  else if (emotion == DIZZY) {
    display.fillCircle(32, 32, 12, WHITE); display.fillCircle(96, 32, 22, WHITE);
    display.fillCircle(36, 26, 4, BLACK); display.fillCircle(102, 40, 6, BLACK);
  }
  else if (emotion == TIRED) {
    display.fillRoundRect(14, 28, 36, 12, 4, WHITE); display.fillRoundRect(78, 28, 36, 12, 4, WHITE);
    display.fillCircle(32 + eyeOffsetX, 32, 4, BLACK); display.fillCircle(96 + eyeOffsetX, 32, 4, BLACK);
    display.drawLine(15, 42, 20, 42, WHITE); display.drawLine(12, 40, 15, 42, WHITE);
    display.drawLine(108, 42, 113, 42, WHITE); display.drawLine(116, 40, 111, 42, WHITE);
    display.drawLine(48, 42, 50, 41, WHITE); display.drawLine(50, 42, 53, 38, WHITE);
    display.drawLine(80, 42, 78, 41, WHITE); display.drawLine(78, 41, 75, 38, WHITE);
  }
  else {
    int baseZoom = (emotion == ANGRY) ? 0 : zoom;

    if (emotion == WINK_LEFT) display.fillRoundRect(14, 30, 36, 4, 2, WHITE); 
    else {
      display.fillRoundRect(14 - baseZoom, 19 - baseZoom, 36 + (baseZoom * 2), 26 + (baseZoom * 2), 10, WHITE); 
      display.fillCircle(32 + eyeOffsetX, 32 + eyeOffsetY, 10 + (baseZoom / 2), BLACK); 
      display.fillCircle(38 + eyeOffsetX, 27 + eyeOffsetY, 2, WHITE);  
    }

    if (emotion == WINK_RIGHT) display.fillRoundRect(78, 30, 36, 4, 2, WHITE); 
    else {
      display.fillRoundRect(78 - baseZoom, 19 - baseZoom, 36 + (baseZoom * 2), 26 + (baseZoom * 2), 10, WHITE); 
      display.fillCircle(96 + eyeOffsetX, 32 + eyeOffsetY, 10 + (baseZoom / 2), BLACK); 
      display.fillCircle(102 + eyeOffsetX, 27 + eyeOffsetY, 2, WHITE); 
    }

    if (emotion == HAPPY) {
      display.fillCircle(32, 64, 35, BLACK); display.fillCircle(96, 64, 35, BLACK);
    }
    else if (emotion == ANGRY) {
      display.fillTriangle(0, 0, 64, 0, 64, 40, BLACK); display.fillTriangle(0, 0, 64, 40, 0, 25, BLACK);
      display.fillTriangle(64, 0, 128, 0, 64, 40, BLACK); display.fillTriangle(128, 0, 128, 25, 64, 40, BLACK);
      int cx = 110; int cy = 10;
      int in = 2 + (zoom / 2); int out = 5 + zoom;       
      display.drawLine(cx - in, cy - in, cx - in, cy - out, WHITE); display.drawLine(cx - in, cy - in, cx - out, cy - in, WHITE); 
      display.drawLine(cx + in, cy - in, cx + in, cy - out, WHITE); display.drawLine(cx + in, cy - in, cx + out, cy - in, WHITE); 
      display.drawLine(cx - in, cy + in, cx - in, cy + out, WHITE); display.drawLine(cx - in, cy + in, cx - out, cy + in, WHITE); 
      display.drawLine(cx + in, cy + in, cx + in, cy + out, WHITE); display.drawLine(cx + in, cy + in, cx + out, cy + in, WHITE); 
    }
    else if (emotion == SAD) {
      display.fillTriangle(0, 0, 64, 0, 0, 38, BLACK); display.fillTriangle(64, 0, 64, 18, 0, 38, BLACK);
      display.fillTriangle(64, 0, 128, 0, 128, 38, BLACK); display.fillTriangle(64, 0, 64, 18, 128, 38, BLACK);
      display.fillCircle(91 + eyeOffsetX, 27 + eyeOffsetY, 2, WHITE); 
      int tearY = 54 + tearOffset; 
      if (tearY < 75) {
          display.fillCircle(32, tearY, 3, WHITE); 
          display.fillTriangle(32, tearY - 6, 29, tearY, 35, tearY, WHITE); 
      }
    }
  }
}

void blinkEyes() {
  display.clearDisplay();
  display.fillRoundRect(12, 30, 40, 4, 2, WHITE);
  display.fillRoundRect(76, 30, 40, 4, 2, WHITE);
//  drawBatteryIcon(104, 0, displayedPercentage, isCharging);
  display.display();
  smartDelay(120); 
}

void resetToNormalFace() {
  currentState = FACE_IDLE;
  currentEyeOffset = 0; 
  currentEmotion = NEUTRAL;
  drawFaceWithOverlay(currentEyeOffset, 0, currentEmotion);
  lastAnimationTime = millis();
  nextAnimationDelay = 3000; 
}

void playEyeRollAnimation() {
  drawFaceWithOverlay(0, 0, NEUTRAL); if(!smartDelay(100)) return;
  drawFaceWithOverlay(-13, -13, NEUTRAL); if(!smartDelay(100)) return;
  drawFaceWithOverlay(0, -13, NEUTRAL); if(!smartDelay(100)) return;
  drawFaceWithOverlay(13, -13, NEUTRAL); if(!smartDelay(100)) return;
  drawFaceWithOverlay(10, 0, NEUTRAL); if(!smartDelay(200)) return;
}

void playWinkAnimation() {
  drawFaceWithOverlay(0, 0, NEUTRAL); if(!smartDelay(100)) return;
  drawFaceWithOverlay(0, 0, WINK_RIGHT); if(!smartDelay(250)) return;
  drawFaceWithOverlay(0, 0, NEUTRAL);
}

void drawSpiral(int cx, int cy, float offsetAngle, bool reverseDirection) {
  for (float theta = 0; theta < 6 * PI; theta += 0.15) {
    float r = 1.2 * theta;
    if (r > 20) break;
    float currentAngle = reverseDirection ? (theta - offsetAngle) : (theta + offsetAngle);
    int x = cx + r * cos(currentAngle);
    int y = cy + r * sin(currentAngle);
    display.fillRect(x, y, 2, 2, WHITE);
  }
}

void playDizzyAnimation() {
  for (int frame = 0; frame < 30; frame++) {
    display.clearDisplay();
    float offset = frame * 0.4; 
    drawSpiral(32, 32, offset, false);
    drawSpiral(96, 32, offset, true);  
//    drawBatteryIcon(104, 0, displayedPercentage, isCharging);
    display.display();
    if (!smartDelay(40)) return; // Stop spinning instantly if clicked!
  }
  blinkEyes(); 
  smartDelay(800); 
}

void drawStatusBar(int x, int y, int percentage, bool isCharging) {
  // 1. Draw Battery (Top Right)
  display.drawRect(x, y, 22, 10, WHITE);
  display.fillRect(x + 22, y + 2, 2, 6, WHITE);
  int fillWidth = map(percentage, 0, 100, 0, 18);
  if (fillWidth > 18) fillWidth = 18;
  if (fillWidth < 0) fillWidth = 0;
  if (fillWidth > 0) display.fillRect(x + 2, y + 2, fillWidth, 6, WHITE);
  if (isCharging) {
    int bx = x - 12; int by = y;
    display.fillTriangle(bx + 4, by, bx, by + 5, bx + 6, by + 5, WHITE);
    display.fillTriangle(bx + 2, by + 4, bx + 7, by + 4, bx + 3, by + 9, WHITE);
  }

  // 2. Draw Wi-Fi (Top Left)
  bool wifiActive = (WiFi.status() == WL_CONNECTED);
  if (wifiActive) {
    // Draw classic Wi-Fi waves
    display.fillCircle(4, y+8, 1, WHITE);
    display.drawCircle(4, y+8, 4, WHITE);
    display.drawCircle(4, y+8, 7, WHITE);
    // Erase the bottom half of the circles to make arches
    display.fillRect(0, y+9, 12, 8, BLACK); 
  } else {
    // Draw an 'X' for disconnected
    display.drawLine(0, y+2, 8, y+10, WHITE);
    display.drawLine(0, y+10, 8, y+2, WHITE);
  }
}

// =======================================================
//                 BUTTON/CLOUD EVENTS
// =======================================================
void executeCloudCommand(String cmd) {
  Serial.println("=== executeCloudCommand CALLED ===");
  Serial.print("Raw received: '"); Serial.print(cmd); Serial.println("'");

  cmd.trim();
  // Do NOT toUpperCase() here — preserve original for display and storage

  Serial.print("After trim: '"); Serial.print(cmd); Serial.println("'");

  String savedMessage = preferences.getString("msg", "");
  Serial.print("Flash says: '"); Serial.print(savedMessage); Serial.println("'");
  Serial.print("RAM inboxMessage: '"); Serial.print(inboxMessage); Serial.println("'");

  if (cmd.length() == 0) return;

  // Case-insensitive comparison for commands only
  String cmdUpper = cmd;
  cmdUpper.toUpperCase();

  if (cmdUpper == "EMPTY" || cmdUpper == "CLEAR") {
    inboxMessage = "";
    preferences.putString("msg", "");
    return;
  }

  // Compare case-insensitively so "popopoop" == "POPOPOOP" == not new
  String savedUpper = savedMessage;
  savedUpper.toUpperCase();
  bool isNewMessage = (cmdUpper != savedUpper);

  Serial.print("isNewMessage: "); Serial.println(isNewMessage ? "YES" : "NO");

  // Store the RAW original (preserves case, spaces, everything)
  inboxMessage = cmd;

  if (isNewMessage) {
    preferences.putString("msg", inboxMessage);
    hasUnreadMessage = true;
    messageReceivedTime = millis();

    if (cmdUpper == "67") {
      playFreaky67Routine();
    } else {
      msgReceivedAnimation();
    }
    lastAnimationTime = millis();
    nextAnimationDelay = 5000;
  }
}

void printSmartText(String msg) {
  int textSize = 2;
  
  // 1. Auto-Scaler: Find the longest single word in the message
  int maxWordLen = 0;
  int currentWordLen = 0;
  for (int i = 0; i <= msg.length(); i++) {
    if (i == msg.length() || msg.charAt(i) == ' ') {
      if (currentWordLen > maxWordLen) maxWordLen = currentWordLen;
      currentWordLen = 0;
    } else {
      currentWordLen++;
    }
  }

  // A size 2 character is 12 pixels wide. 128 / 12 = 10 chars max per line.
  // If a word is longer than 10 letters, we MUST shrink the font to fit it.
  if (maxWordLen > 10) textSize = 1;
  
  display.setTextSize(textSize);
  display.setTextWrap(false); // Turn off the library's character wrap

  // 2. Custom Word-Wrap Engine
  int cursorX = 0;
  int cursorY = 20;
  int charWidth = (textSize == 2) ? 12 : 6;
  int lineHeight = (textSize == 2) ? 16 : 8;
  
  display.setCursor(cursorX, cursorY);
  
  String currentWord = "";
  for (int i = 0; i <= msg.length(); i++) {
    char c = (i < msg.length()) ? msg.charAt(i) : ' ';
    
    if (c == ' ' || i == msg.length()) {
      int wordPixelLength = currentWord.length() * charWidth;
      
      // If the word won't fit on the rest of this line, drop down a line!
      if (cursorX + wordPixelLength > 128 && cursorX > 0) {
        cursorX = 0;
        cursorY += lineHeight;
        display.setCursor(cursorX, cursorY);
      }
      
      display.print(currentWord);
      display.print(" ");
      
      cursorX = display.getCursorX(); // Let the screen track exact pixel position
      currentWord = ""; 
    } else {
      currentWord += c;
    }
  }
}

void playTransitionAnimation() {
  // Show LOVE right before displaying the text or image!
  drawFaceWithOverlay(0, 0, LOVE);
  delay(800); 
}

void playWifiConnectedAnimation() {
  display.clearDisplay();
  // pulsating Wi-Fi icon
  display.fillCircle(64, 32, 10, WHITE);
  display.display();
  delay(200);
  display.fillCircle(64, 32, 20, WHITE);
  display.display();
  delay(200);
}

void singleClickEvent() {
  if (currentState != SHOWING_TEXT) {
    snappyMove(centerAngle);
    playTransitionAnimation();
  }
  
  currentState = SHOWING_TEXT; 
  stateTimer = millis();
  display.clearDisplay();

  //prioritize local memory over Wi-Fi status!
  if (inboxMessage != "") {
    printSmartText(inboxMessage);
    
    // Trigger the Post-Read Happiness!
    hasUnreadMessage = false; 
    justReadMessage = true;
    messageReadTime = millis();
    
  } else if (WiFi.status() != WL_CONNECTED) {
    // Only complain about Wi-Fi if we ALSO have no saved message
    printSmartText("NO WIFI");
  } else {
    printSmartText("NO MSG");
  }

  drawStatusBar(104, 0, displayedPercentage, isCharging);
  display.display();
}

void doubleClickEvent() {
  // If we are ALREADY showing an image, skip the centering and animation!
  if (currentState != SHOWING_IMAGE) {
    snappyMove(centerAngle);
    playTransitionAnimation();
  }
  
  currentState = SHOWING_IMAGE; 
  stateTimer = millis();
  
  static int lastPick = -1; 
  int randomPick;
  
  do {
    randomPick = random(0, TOTAL_IMAGES); 
  } while (randomPick == lastPick);
  
  lastPick = randomPick; 
  
  display.clearDisplay();
  display.drawBitmap(0, 0, imageArray[randomPick], 128, 64, WHITE); 
  display.display();
}

// Standard Adafruit MQTT Connect Function

void MQTT_connect() {
  if (mqtt.connected()) return;
  if (millis() - lastMqttRetry < 5000) return;

  Serial.print("Attempting MQTT connection... ");
  int8_t ret = mqtt.connect();

  if (ret == 0) {
    Serial.println("MQTT Connected!");
  } else {
    Serial.print("MQTT FAILED: ");
    Serial.println(mqtt.connectErrorString(ret));
    mqtt.disconnect();
  }
  lastMqttRetry = millis();
}




// =======================================================
//   DEVELOPER DEBUG HUD (Comment out when done tuning!)
// =======================================================
void drawDebugHUD() {
  display.setTextSize(1);
  display.setCursor(0, 56); // Bottom left corner
  display.print("V:");
  display.print(currentVoltage); 
  display.print(" P:");
  display.print(displayedPercentage);
  display.print("%");
}

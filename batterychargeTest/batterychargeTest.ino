#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define SDA_PIN D2
#define SCL_PIN D3
#define BATTERY_PIN D0 
#define CHARGE_PIN D1 // Hardware USB Sense pin

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

int displayedPercentage = -1; // -1 means it hasn't been set yet
unsigned long lastCheckTime = 0;

void setup() {
  pinMode(CHARGE_PIN, INPUT);

  Wire.begin(SDA_PIN, SCL_PIN);
  if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    if(!display.begin(SSD1306_SWITCHCAPVCC, 0x3D)) for(;;); 
  }
  display.setTextColor(WHITE);

  // Take a deeply averaged baseline reading before we start
  getStableVoltage(); 
}

// THE SHOCK ABSORBER: Reads the battery 50 times to eliminate noise
float getStableVoltage() {
  long totalRaw = 0;
  for(int i = 0; i < 50; i++) {
    totalRaw += analogRead(BATTERY_PIN);
    delay(2);
  }
  float avgRaw = totalRaw / 50.0;
  return ((avgRaw / 4095.0) * 3.3) * 2.51; // Your exact calibration!
}

void loop() {
  unsigned long currentMillis = millis();

  if (currentMillis - lastCheckTime >= 1000) {
    
    // 1. THE HARDWARE SENSE
    bool isCharging = (digitalRead(CHARGE_PIN) == HIGH);

    // 2. Get the perfectly smoothed battery voltage
    float trueVoltage = getStableVoltage();

    // 3. Calculate Raw Math Percentage
    int rawPercentage = (trueVoltage - 3.2) / (4.2 - 3.2) * 100;
    if (rawPercentage < 0) rawPercentage = 0;
    if (rawPercentage > 100) rawPercentage = 100;

    // 4. THE PHONE TRICK (Locking the percentage)
    if (displayedPercentage == -1) {
      displayedPercentage = rawPercentage; 
    } else {
      if (isCharging) {
        if (rawPercentage > displayedPercentage) displayedPercentage = rawPercentage;
      } else {
        if (rawPercentage < displayedPercentage) displayedPercentage = rawPercentage;
      }
    }

    lastCheckTime = currentMillis;

    // --- DRAW TO OLED DASHBOARD ---
    display.clearDisplay();
    
    // Header Text
    display.setTextSize(1);
    display.setCursor(0, 0);
    display.print("BATT SENSOR");

    // Draw the new Battery UI Element at the top right!
    // (X position, Y position, Percentage, Charging Status)
    drawBatteryIcon(100, 0, displayedPercentage, isCharging);

    // Large Voltage Readout
    display.setTextSize(2);
    display.setCursor(0, 20);
    display.print(trueVoltage);
    display.print(" V");

    // Large Percentage Readout
    display.setCursor(0, 45);
    display.print(displayedPercentage);
    display.print(" %");

    display.display();
  }
}

// =======================================================
//               GRAPHICS ENGINE HELPERS
// =======================================================

void drawBatteryIcon(int x, int y, int percentage, bool isCharging) {
  // 1. Draw the Battery Outline (Main body)
  display.drawRect(x, y, 22, 10, WHITE);
  
  // 2. Draw the Battery Nub (Positive terminal on the right)
  display.fillRect(x + 22, y + 2, 2, 6, WHITE);

  // 3. Draw the Fill Level
  // Map the 0-100 percentage to a pixel width of 0-18
  int fillWidth = map(percentage, 0, 100, 0, 18);
  
  // Safety clamp so the graphics don't bleed outside the box
  if (fillWidth > 18) fillWidth = 18;
  if (fillWidth < 0) fillWidth = 0;
  
  // Draw the actual liquid core of the battery
  if (fillWidth > 0) {
    display.fillRect(x + 2, y + 2, fillWidth, 6, WHITE);
  }

  // 4. Draw the Lightning Bolt (if charging)
  if (isCharging) {
    int bx = x - 12; // Push the bolt 12 pixels to the left of the battery
    int by = y;
    
    // A geometric lightning bolt built out of two overlapping triangles
    // Top triangle
    display.fillTriangle(bx + 4, by, bx, by + 5, bx + 6, by + 5, WHITE);
    // Bottom triangle
    display.fillTriangle(bx + 2, by + 4, bx + 7, by + 4, bx + 3, by + 9, WHITE);
  }
}

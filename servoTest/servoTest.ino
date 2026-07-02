#include <Servo.h>

Servo headServo;
const int servoPin = D1; // GPIO 5 on ESP8266

int currentAngle = 90; 
unsigned long lastMoveTime = 0;
int nextMoveDelay = 2000; 

void setup() {
  Serial.begin(115200);
  headServo.attach(servoPin, 500, 2400);
  
  headServo.write(currentAngle);
  delay(1000);
  Serial.println("Hyper-Alert Droid Active!");
}

void snappyMove(int targetAngle) {
  // FASTER: Randomly select between 1ms (maximum speed) and 4ms
  int snapSpeed = random(1, 5); 

  if (targetAngle > currentAngle) {
    for (int i = currentAngle; i <= targetAngle; i += 4) { 
      headServo.write(i);
      delay(snapSpeed); 
    }
  } else {
    for (int i = currentAngle; i >= targetAngle; i -= 4) { 
      headServo.write(i);
      delay(snapSpeed);
    }
  }
  headServo.write(targetAngle);
  currentAngle = targetAngle; 
}

void loop() {
  unsigned long currentMillis = millis();

  if (currentMillis - lastMoveTime >= nextMoveDelay) {
    
    int randomAngle;
    
    do {
      randomAngle = random(30, 151); 
    } while (abs(randomAngle - currentAngle) < 45); // 30: min angle gia na kanei thn kinhsh -> apofygh kinhshs apo 90 se 93 moires px = poly mikr kinhsh 
   // => twra kineitai mono an h diafora tyxaias gwnias einai 30moires +
    
    Serial.print("Snapping to: ");
    Serial.println(randomAngle);

    snappyMove(randomAngle);

    // DROID PERSONALITY: 50% chance to do a "double-take" twitch
    if (random(1, 100) <= 70) { 
      delay(100); // FASTER: Shorter pause before the twitch
      
      int twitchAngle = currentAngle + random(-15, 16); 
      if(twitchAngle < 30) twitchAngle = 30;
      if(twitchAngle > 150) twitchAngle = 150;
      
      snappyMove(twitchAngle);
      Serial.println("Twitch!");
    }

    // SPORADIC TIMING ENGINE
    int mood = random(1, 100);
    if (mood <= 5) {
      // 8% Chance: "Deep Thought" (Stares into space for 40 to 60 seconds)
      nextMoveDelay = random(40000, 60000);
      Serial.println("Mood: Deep Thought...");
    } else if (mood <= 40) {
      // 32% Chance: "Jittery" (Moves again almost immediately)
      nextMoveDelay = random(500, 1500);
      Serial.println("Mood: Jittery!");
    } else {
      // 60% Chance: Standard wait (7 to 20 seconds)
      nextMoveDelay = random(7000, 20000);
    }
    
    lastMoveTime = millis(); 
  }
}

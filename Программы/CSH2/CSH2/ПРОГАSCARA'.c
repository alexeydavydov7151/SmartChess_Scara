#include <Arduino.h>
#include <Servo.h>
#include <math.h>
#include <ctype.h>
#include <string.h>
#include <stdlib.h>

// SmartChess: UNO + CNC Shield V3 + 2 x A4988 + MG995 + MOSFET
// X is the first joint, Z is the second joint.
const byte X_STEP = 2, X_DIR = 5, X_LIMIT = 9;  // X+
const byte Z_STEP = 4, Z_DIR = 7, Z_LIMIT = 11; // Z+
const byte EN_PIN = 8;
const byte SERVO_PIN = 12;  // SpnEn
const byte MAGNET_PIN = 10; // Y+

const byte X_HOME_DIR = HIGH;
const byte Z_HOME_DIR = LOW;
const byte LIMIT_ACTIVE = LOW;
const byte MAGNET_ON_LEVEL = HIGH;
const byte MAGNET_OFF_LEVEL = LOW;

const long MOTOR_STEPS = 200;
const long MICROSTEPS = 8; // A4988: MS1 and MS2 installed, MS3 absent
const long REDUCTION = 3;
const long STEPS_REV = MOTOR_STEPS * MICROSTEPS * REDUCTION;
const long MAX_HOME_STEPS = STEPS_REV;
const float X_HOME_BACK_DEG = 116.0f; // values from supplied sketch
const float Z_HOME_BACK_DEG = 210.0f;

const unsigned int HOME_SLOW = 2000, HOME_FAST = 700;
const unsigned int MOVE_SLOW = 1800, MOVE_FAST = 600;
const long ACCEL_STEPS = 300;

const int SERVO_UP = 90, SERVO_DOWN = 160;
const unsigned long SERVO_SPEED_MS = 25;
const unsigned long GRAB_DELAY_MS = 500;
const unsigned long RELEASE_DELAY_MS = 500;
const unsigned long TEST_MAGNET_DELAY_MS = 5000;

// Board coordinates: A1 near (17.5,17.5), H8 near (262.5,262.5).
// Looking down from above, +X is right, +Y goes A1 -> A8.
const float BOARD_SIZE_MM = 280.0f;
const float SQUARE_MM = BOARD_SIZE_MM / 8.0f;
const float L1_MM = 175.0f;
const float L2_MM = 210.0f;

// Measured location of X/J1 relative to bottom-left corner of the board.
const float BASE_X_MM = 145.0f;
const float BASE_Y_MM = -70.0f;
// Measured electromagnet tip after HOME (mm).
const float TIP_HOME_X_MM = 160.0f;
const float TIP_HOME_Y_MM = 320.0f;

// Measured absolute angles of arms after homing and backing off.
// First angle: angle of link 1 to board +X, counterclockwise positive.
// Second angle: relative angle link 2 - link 1, CCW positive.
// These values CANNOT be determined from the 135/210-degree backoff alone.
const float X_HOME_ABS_DEG = 90.0f; // TENTATIVE: J1 points along board +Y
const float Z_HOME_ABS_DEG = 0.0f;  // TENTATIVE: links point same way (NOT validated)

// DIR level that INCREASES mathematical joint angle when turning that motor.
// Must be checked individually; neither HIGH nor LOW intrinsically means CCW.
const byte X_POSITIVE_DIR = LOW;  // EXAMPLE; VERIFY
const byte Z_POSITIVE_DIR = HIGH; // EXAMPLE; VERIFY

// IK elbow branch: +1 => elbow CCW (positive), -1 => elbow CW (negative).
const int ELBOW_BRANCH = +1;

const bool COORDINATES_CALIBRATED = true;

Servo servo;
bool stopped = false;
bool homed = false;
bool magnetIsOn = false;
bool servoEnabled = true;
int servoAngle = SERVO_UP;
float xAngleDeg = X_HOME_ABS_DEG;
float zAngleDeg = Z_HOME_ABS_DEG;

char input[32];
byte inputLen = 0;

void magnetOff()
{
  digitalWrite(MAGNET_PIN, MAGNET_OFF_LEVEL);
  magnetIsOn = false;
}
void magnetOn()
{
  digitalWrite(MAGNET_PIN, MAGNET_ON_LEVEL);
  magnetIsOn = true;
}
void disableSteppers() { digitalWrite(EN_PIN, HIGH); }
void enableSteppers()
{
  digitalWrite(EN_PIN, LOW);
  delay(20);
}

void stopAll()
{
  stopped = true;
  homed = false; // position is no longer trustworthy after interruption
  magnetOff();
  disableSteppers();
  digitalWrite(X_STEP, LOW);
  digitalWrite(Z_STEP, LOW);
  if (servo.attached())
    servo.detach();
  servoEnabled = false;
  Serial.println(F("STOP: all commands aborted; re-home before MOVE"));
}

// During blocking movements only the single letter 's' is needed to stop.
// Full STOP also works because it begins with S. Remaining text is ignored.
bool checkStop()
{
  if (stopped)
    return true;
  while (Serial.available())
  {
    char c = Serial.read();
    if (c == 's' || c == 'S')
    {
      stopAll();
      return true;
    }
  }
  return false;
}

bool waitSafely(unsigned long duration)
{
  unsigned long began = millis();
  while (millis() - began < duration)
  {
    if (checkStop())
      return false;
    delay(1);
  }
  return true;
}

void pulseStep(byte pin, unsigned int delayUs)
{
  digitalWrite(pin, HIGH);
  delayMicroseconds(delayUs);
  digitalWrite(pin, LOW);
  delayMicroseconds(delayUs);
}

bool limitPressed(byte pin)
{
  if (digitalRead(pin) != LIMIT_ACTIVE)
    return false;
  delay(5);
  return digitalRead(pin) == LIMIT_ACTIVE;
}
long degreesToSteps(float deg)
{
  return lroundf(deg * ((float)STEPS_REV / 360.0f));
}

bool moveSingleSmooth(byte stepPin, long n)
{
  long ramp = min((long)ACCEL_STEPS, n / 2);
  for (long i = 0; i < n; ++i)
  {
    if (checkStop())
      return false;
    long progress = min(i, min(ramp, n - 1 - i));
    unsigned int d = MOVE_SLOW;
    if (ramp > 0)
      d = MOVE_SLOW -
          (unsigned long)(MOVE_SLOW - MOVE_FAST) * progress / ramp;
    pulseStep(stepPin, d);
  }
  return true;
}

bool homeJoint(byte stepPin, byte dirPin, byte limitPin,
               byte searchDir, float backAngle, const char *label)
{
  Serial.print(F("Searching "));
  Serial.println(label);
  if (limitPressed(limitPin))
  {
    Serial.println(F("ERROR: limit already pressed"));
    return false;
  }
  digitalWrite(dirPin, searchDir);
  delay(20);
  bool found = false;
  for (long i = 0; i < MAX_HOME_STEPS; ++i)
  {
    if (checkStop())
      return false;
    if (limitPressed(limitPin))
    {
      found = true;
      break;
    }
    unsigned int d = HOME_FAST;
    if (i < ACCEL_STEPS)
      d = HOME_SLOW -
          (unsigned long)(HOME_SLOW - HOME_FAST) * i / ACCEL_STEPS;
    pulseStep(stepPin, d);
  }
  if (checkStop())
    return false;
  if (limitPressed(limitPin))
    found = true;
  if (!found)
  {
    Serial.println(F("ERROR: HOME not found"));
    return false;
  }
  Serial.print(F("Found "));
  Serial.println(label);
  digitalWrite(dirPin, searchDir == HIGH ? LOW : HIGH);
  delay(20);
  if (!moveSingleSmooth(stepPin, degreesToSteps(backAngle)))
    return false;
  if (limitPressed(limitPin))
  {
    Serial.println(F("ERROR: switch still pressed"));
    return false;
  }
  Serial.print(F("Backoff done: "));
  Serial.println(backAngle);
  return true;
}

// Coordinated two-axis joint-space interpolation.
// Both joints start and finish together; path is NOT Cartesian-linear.
bool moveJointAngles(float targetX, float targetZ)
{
  if (!homed || stopped)
    return false;

  long dx = lroundf(
      (targetX - xAngleDeg) *
      ((float)STEPS_REV / 360.0f) * 1.40f);

  // Поправка для второго сустава Z
  long dz = lroundf(
      (targetZ - zAngleDeg) *
      ((float)STEPS_REV / 360.0f) * 1.40f);
  unsigned long ax = labs(dx), az = labs(dz);
  unsigned long ticks = max(ax, az);
  if (ticks == 0)
    return true;
  digitalWrite(X_DIR, (dx >= 0) ? X_POSITIVE_DIR : !X_POSITIVE_DIR);
  digitalWrite(Z_DIR, (dz >= 0) ? Z_POSITIVE_DIR : !Z_POSITIVE_DIR);
  delay(20);
  unsigned long ex = 0, ez = 0;
  long ramp = min((long)ACCEL_STEPS, (long)(ticks / 2));
  for (unsigned long i = 0; i < ticks; ++i)
  {
    if (checkStop())
      return false;
    unsigned long progress = min(i, min((unsigned long)ramp, ticks - 1 - i));
    unsigned int d = MOVE_SLOW;
    if (ramp > 0)
      d = MOVE_SLOW - (unsigned long)(MOVE_SLOW - MOVE_FAST) * progress / ramp;
    ex += ax;
    ez += az;
    bool px = false, pz = false;
    if (ex >= ticks)
    {
      px = true;
      ex -= ticks;
    }
    if (ez >= ticks)
    {
      pz = true;
      ez -= ticks;
    }
    if (px)
      digitalWrite(X_STEP, HIGH);
    if (pz)
      digitalWrite(Z_STEP, HIGH);
    delayMicroseconds(d);
    if (px)
      digitalWrite(X_STEP, LOW);
    if (pz)
      digitalWrite(Z_STEP, LOW);
    delayMicroseconds(d);
  }
  // Model tracked using generated step counts, reducing accumulated rounding.
  xAngleDeg += ((float)dx) * 360.0f /
               (STEPS_REV * 1.40f);
  zAngleDeg += ((float)dz) * 360.0f /
               (STEPS_REV * 1.40f);
  return true;
}

bool solveIK(float x, float y, float &shoulder, float &elbow)
{
  float dx = x - BASE_X_MM, dy = y - BASE_Y_MM;
  float r2 = dx * dx + dy * dy;
  float cosine = (r2 - L1_MM * L1_MM - L2_MM * L2_MM) / (2.0f * L1_MM * L2_MM);
  if (cosine < -1.0f || cosine > 1.0f)
    return false;
  float t2 = ELBOW_BRANCH * acosf(cosine);
  float t1 = atan2f(dy, dx) - atan2f(L2_MM * sinf(t2), L1_MM + L2_MM * cosf(t2));
  shoulder = t1 * 180.0f / PI;
  elbow = t2 * 180.0f / PI;
  return true;
}

bool squareToXY(char file, char rank, float &x, float &y)
{
  file = toupper(file);
  if (file < 'A' || file > 'H' || rank < '1' || rank > '8')
    return false;
  x = ((file - 'A') + 0.5f) * SQUARE_MM;
  y = ((rank - '1') + 0.5f) * SQUARE_MM;
  return true;
}

// Resolve angular wrap to shortest equivalent angle near current angle.
float nearAngle(float destination, float reference)
{
  while (destination - reference > 180.0f)
    destination -= 360.0f;
  while (destination - reference < -180.0f)
    destination += 360.0f;
  return destination;
}

bool moveToSquare(char file, char rank)
{
  float x, y, shoulder, elbow;
  if (!squareToXY(file, rank, x, y) || !solveIK(x, y, shoulder, elbow))
  {
    Serial.println(F("ERROR: bad or unreachable square"));
    return false;
  }
  shoulder = nearAngle(shoulder, xAngleDeg);
  elbow = nearAngle(elbow, zAngleDeg);
  Serial.print(F("Square "));
  Serial.print(file);
  Serial.print(rank);
  Serial.print(F("  XY="));
  Serial.print(x);
  Serial.print(',');
  Serial.println(y);
  Serial.print(F("  joint X/Z="));
  Serial.print(shoulder);
  Serial.print('/');
  Serial.println(elbow);
  return moveJointAngles(shoulder, elbow);
}

bool servoTo(int angle)
{
  if (!servoEnabled)
    return false;
  if (!servo.attached())
    servo.attach(SERVO_PIN);
  while (servoAngle != angle)
  {
    if (checkStop())
      return false;
    servoAngle += (servoAngle < angle ? 1 : -1);
    servo.write(servoAngle);
    if (!waitSafely(SERVO_SPEED_MS))
      return false;
  }
  // Allow the physical servo to settle after last command.
  return waitSafely(250);
}

void homeBoth()
{
  if (stopped)
  {
    Serial.println(F("Send START first"));
    return;
  }
  if (magnetIsOn)
  {
    Serial.println(F("ERROR: magnet on"));
    return;
  }
  if (!servoTo(SERVO_UP))
    return;
  homed = false;
  if (limitPressed(X_LIMIT) || limitPressed(Z_LIMIT))
  {
    Serial.println(F("ERROR: LIMIT active before HOME"));
    return;
  }
  enableSteppers();
  if (!homeJoint(X_STEP, X_DIR, X_LIMIT, X_HOME_DIR, X_HOME_BACK_DEG, "X"))
    goto failed;
  if (!homeJoint(Z_STEP, Z_DIR, Z_LIMIT, Z_HOME_DIR, Z_HOME_BACK_DEG, "Z"))
    goto failed;
  xAngleDeg = X_HOME_ABS_DEG;
  zAngleDeg = Z_HOME_ABS_DEG;
  homed = true;
  Serial.println(F("HOME OK (X then Z); position model reset"));
  Serial.println(F("Reported HOME tip: X=145 mm Y=340 mm"));
  if (!COORDINATES_CALIBRATED)
    Serial.println(F("MOVE locked: link geometry/angles/DIR require calibration"));
  return;
failed:
  disableSteppers();
  homed = false;
  Serial.println(F("HOME FAILED; no MOVE allowed"));
}

// Preserve original standalone CYCLE behavior: at UP, hold 5 sec then release.
void testCycle()
{
  if (!servoEnabled || stopped)
    return;
  if (!servoTo(SERVO_DOWN))
    return;
  magnetOn();
  if (!waitSafely(GRAB_DELAY_MS))
    return;
  if (!servoTo(SERVO_UP))
    return;
  if (!waitSafely(TEST_MAGNET_DELAY_MS))
    return;
  magnetOff();
  Serial.println(F("CYCLE done"));
}

void movePiece(char fromFile, char fromRank, char toFile, char toRank)
{
  if (stopped || !servoEnabled)
  {
    Serial.println(F("Send START first"));
    return;
  }
  if (!homed)
  {
    Serial.println(F("Run HOME first"));
    return;
  }
  if (!COORDINATES_CALIBRATED)
  {
    Serial.println(F("CALIBRATION REQUIRED: check base and joint angle settings"));
    return;
  }
  float x, y, a, b;
  if (!squareToXY(fromFile, fromRank, x, y) || !solveIK(x, y, a, b) ||
      !squareToXY(toFile, toRank, x, y) || !solveIK(x, y, a, b))
  {
    Serial.println(F("ERROR: invalid or unreachable square"));
    return;
  }
  if (magnetIsOn)
  {
    Serial.println(F("ERROR: magnet already on"));
    return;
  }
  Serial.println(F("MOVE: source"));
  if (!servoTo(SERVO_UP))
    return;
  if (!moveToSquare(fromFile, fromRank))
    return;
  if (!servoTo(SERVO_DOWN))
    return;
  magnetOn();
  if (!waitSafely(GRAB_DELAY_MS))
    return;
  if (!servoTo(SERVO_UP))
    return;
  Serial.println(F("MOVE: destination"));
  if (!moveToSquare(toFile, toRank))
    return;
  if (!servoTo(SERVO_DOWN))
    return;
  magnetOff();
  if (!waitSafely(RELEASE_DELAY_MS))
    return;
  if (!servoTo(SERVO_UP))
    return;
  Serial.println(F("MOVE COMPLETE"));
}

void executeCommand(char *cmd)
{
  // =======================================
  // РУЧНАЯ КАЛИБРОВКА СУСТАВОВ
  // =======================================

  if (strncmp(cmd, "JX ", 3) == 0)
  {

    if (!homed || stopped)
    {
      Serial.println("RUN HOME FIRST");
      return;
    }

    float angle = atof(cmd + 3);

    Serial.print("MOVING X TO ");
    Serial.println(angle);

    moveJointAngles(angle, zAngleDeg);
    return;
  }

  if (strncmp(cmd, "JZ ", 3) == 0)
  {

    if (!homed || stopped)
    {
      Serial.println("RUN HOME FIRST");
      return;
    }

    float angle = atof(cmd + 3);

    Serial.print("MOVING Z TO ");
    Serial.println(angle);

    moveJointAngles(xAngleDeg, angle);
    return;
  }
  if (strcmp(cmd, "STOP") == 0 || strcmp(cmd, "S") == 0)
  {
    stopAll();
    return;
  }
  if (strcmp(cmd, "START") == 0)
  {
    stopped = false;
    servoEnabled = true;
    servo.write(servoAngle);
    if (!servo.attached())
      servo.attach(SERVO_PIN);
    Serial.println(F("START: servo enabled; HOME required if stopped"));
    return;
  }
  if (strcmp(cmd, "LIMITS") == 0)
  {
    Serial.print(F("X: "));
    Serial.println(limitPressed(X_LIMIT) ? F("PRESSED") : F("OPEN"));
    Serial.print(F("Z: "));
    Serial.println(limitPressed(Z_LIMIT) ? F("PRESSED") : F("OPEN"));
    return;
  }
  if (strcmp(cmd, "HOME") == 0)
  {
    homeBoth();
    return;
  }
  if (strcmp(cmd, "CYCLE") == 0)
  {
    testCycle();
    return;
  }
  if (strncmp(cmd, "MOVE ", 5) == 0)
  {
    char f1 = 0, r1 = 0, f2 = 0, r2 = 0, extra = 0;
    int n = sscanf(cmd + 5, " %c%c %c%c %c", &f1, &r1, &f2, &r2, &extra);
    if (n == 4)
      movePiece(f1, r1, f2, r2);
    else
      Serial.println(F("Format: MOVE E2 E4"));
    return;
  }
  if (strcmp(cmd, "90") == 0 || strcmp(cmd, "145") == 0)
  {
    int angle = atoi(cmd);
    if (servoTo(angle))
    {
      if (angle == SERVO_DOWN)
        magnetOn();
      else if (magnetIsOn && waitSafely(TEST_MAGNET_DELAY_MS))
        magnetOff();
    }
    return;
  }
  Serial.println(F("Commands: HOME, MOVE E2 E4, LIMITS, CYCLE, 90, 145, STOP, START"));
}

void setup()
{
  digitalWrite(MAGNET_PIN, MAGNET_OFF_LEVEL);
  pinMode(MAGNET_PIN, OUTPUT);
  digitalWrite(EN_PIN, HIGH);
  pinMode(EN_PIN, OUTPUT);
  pinMode(X_STEP, OUTPUT);
  pinMode(X_DIR, OUTPUT);
  pinMode(Z_STEP, OUTPUT);
  pinMode(Z_DIR, OUTPUT);
  pinMode(X_LIMIT, INPUT_PULLUP);
  pinMode(Z_LIMIT, INPUT_PULLUP);
  digitalWrite(X_STEP, LOW);
  digitalWrite(Z_STEP, LOW);
  Serial.begin(115200);
  servo.write(SERVO_UP);
  servo.attach(SERVO_PIN);
  Serial.println(F("SMARTCHESS READY: HOME, MOVE E2 E4, LIMITS, CYCLE, STOP, START"));
  Serial.println(F("Board: 280 x 280 mm, cells 35 x 35 mm"));
  Serial.println(F("J1 base: (145,0), HOME tip measured: (145,340)"));
  Serial.println(F("Before MOVE measure J2 Y, effective L2, angular zero, DIR!"));
}

void loop()
{
  while (Serial.available())
  {
    char c = Serial.read();
    if (c == '\r' || c == '\n')
    {
      if (inputLen > 0)
      {
        input[inputLen] = '\0';
        executeCommand(input);
        inputLen = 0;
      }
    }
    else if (inputLen < sizeof(input) - 1)
    {
      input[inputLen++] = toupper((unsigned char)c);
    }
    else
    {
      inputLen = 0;
      Serial.println(F("Command too long"));
    }
  }
}
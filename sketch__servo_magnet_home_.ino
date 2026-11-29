
#include <Arduino.h>
#include <Servo.h>
#include <string.h>
#include <stdlib.h>

// =======================================
// SMART CHESS SCARA
// Arduino UNO + CNC Shield V3
// =======================================

// =======================================
// ПЕРВЫЙ ДВИГАТЕЛЬ X (J1)
// =======================================

const byte X_STEP = 2;
const byte X_DIR = 5;
const byte X_LIMIT = 9;   // X+

// =======================================
// ВТОРОЙ ДВИГАТЕЛЬ Z (J2)
// =======================================

const byte Z_STEP = 4;
const byte Z_DIR = 7;
const byte Z_LIMIT = 11;  // Z+

// =======================================
// ОСТАЛЬНЫЕ ПИНЫ
// =======================================

const byte EN_PIN = 8;
const byte SERVO_PIN = 12;   // SpnEn
const byte MAGNET_PIN = 10;  // Y+

Servo myServo;

// =======================================
// НАСТРОЙКИ ШАГОВЫХ ДВИГАТЕЛЕЙ
// =======================================

// NEMA17
const long MOTOR_STEPS = 200;

// A4988: MS1 + MS2
const long MICROSTEPS = 8;

// Редукция 1:3
const long REDUCTION = 3;

const long STEPS_REV =
    MOTOR_STEPS * MICROSTEPS * REDUCTION;

// Максимум поиска 360 градусов
const long MAX_HOME_STEPS = STEPS_REV;

// =======================================
// УГЛЫ ПОСЛЕ HOMING
// =======================================

// Первый двигатель X
const int X_ANGLE = 135;

// Второй двигатель Z
const int Z_ANGLE = 210;

// =======================================
// НАПРАВЛЕНИЯ ПОИСКА HOME
// =======================================

// X оставляем как раньше
const byte X_HOME_DIR = HIGH;

// Z ИЗМЕНИЛИ НА ПРОТИВОПОЛОЖНОЕ!
// Раньше было HIGH
const byte Z_HOME_DIR = LOW;

// Концевики активны при LOW
const byte LIMIT_ACTIVE = LOW;

// =======================================
// СКОРОСТИ ШАГОВЫХ ДВИГАТЕЛЕЙ
// =======================================

const unsigned int HOME_SLOW = 3500;
const unsigned int HOME_FAST = 1200;

const unsigned int MOVE_SLOW = 3000;
const unsigned int MOVE_FAST = 800;

const long ACCEL_STEPS = 300;

// =======================================
// НАСТРОЙКИ MG995
// =======================================

const int SERVO_UP = 90;
const int SERVO_DOWN = 145;

const unsigned long SERVO_SPEED = 25;

// Пауза перед подъёмом
const unsigned long GRAB_DELAY = 500;

// Магнит выключится через 5 секунд
// после достижения серво 90 градусов
const unsigned long MAGNET_DELAY = 5000;

// =======================================
// MOSFET
// =======================================

const byte MAGNET_ON = HIGH;
const byte MAGNET_OFF = LOW;

// =======================================
// ПЕРЕМЕННЫЕ
// =======================================

bool stopped = false;
bool homing = false;
bool servoEnabled = true;

bool magnetEnabled = false;
bool waitingMagnetOff = false;

int currentAngle = SERVO_UP;
int targetAngle = SERVO_UP;

unsigned long lastServoStep = 0;
unsigned long magnetTimer = 0;
unsigned long grabTimer = 0;

// =======================================
// СОСТОЯНИЯ СЕРВОПРИВОДА
// =======================================

enum CycleState {
  MANUAL,
  AUTO_DOWN,
  AUTO_GRAB,
  AUTO_UP,
  AUTO_WAIT
};

CycleState cycleState = MANUAL;

// Буфер команд
char commandBuffer[20];
byte commandIndex = 0;

// =======================================
// ЭЛЕКТРОМАГНИТ
// =======================================

void magnetOn() {
  waitingMagnetOff = false;

  digitalWrite(MAGNET_PIN, MAGNET_ON);
  magnetEnabled = true;

  Serial.println("MAGNET ON");
}

void magnetOff() {
  waitingMagnetOff = false;

  digitalWrite(MAGNET_PIN, MAGNET_OFF);
  magnetEnabled = false;

  Serial.println("MAGNET OFF");
}

// =======================================
// ШАГОВЫЕ ДВИГАТЕЛИ
// =======================================

void enableMotors() {
  digitalWrite(EN_PIN, LOW);
  delay(20);
}

void disableMotors() {
  digitalWrite(EN_PIN, HIGH);
}

long angleToSteps(int angle) {
  return (STEPS_REV * angle + 180L) / 360L;
}

void motorStep(byte pin, unsigned int d) {
  digitalWrite(pin, HIGH);
  delayMicroseconds(d);

  digitalWrite(pin, LOW);
  delayMicroseconds(d);
}

bool limitPressed(byte pin) {
  if (digitalRead(pin) != LIMIT_ACTIVE) {
    return false;
  }

  delay(5);

  return digitalRead(pin) == LIMIT_ACTIVE;
}

// =======================================
// ОБЩАЯ ОСТАНОВКА
// =======================================

void stopAll() {
  stopped = true;
  homing = false;

  cycleState = MANUAL;
  targetAngle = currentAngle;

  magnetOff();
  disableMotors();

  digitalWrite(X_STEP, LOW);
  digitalWrite(Z_STEP, LOW);

  if (myServo.attached()) {
    myServo.detach();
  }

  servoEnabled = false;

  Serial.println("!!! STOP !!!");
}

// =======================================
// ПРОВЕРКА ОСТАНОВКИ ПРИ HOMING
// =======================================

bool stopRequested() {
  if (stopped) return true;

  while (Serial.available()) {
    char c = Serial.read();

    if (c == 's' || c == 'S') {
      stopAll();
      return true;
    }
  }

  return false;
}

// =======================================
// ПЛАВНЫЙ ПОВОРОТ ШАГОВОГО ДВИГАТЕЛЯ
// =======================================

bool moveSmooth(byte pin, long steps) {
  long ramp = ACCEL_STEPS;

  if (steps < 2 * ramp) {
    ramp = steps / 2;
  }

  for (long i = 0; i < steps; i++) {
    if (stopRequested()) return false;

    long progress = ramp;

    if (i < ramp) {
      progress = i;
    }
    else if (i >= steps - ramp) {
      progress = steps - 1 - i;
    }

    unsigned int d = MOVE_SLOW;

    if (ramp > 0) {
      d = MOVE_SLOW -
          (unsigned long)(MOVE_SLOW - MOVE_FAST)
          * progress / ramp;
    }

    motorStep(pin, d);
  }

  return true;
}

// =======================================
// HOMING ОДНОГО СУСТАВА
// =======================================

bool homeJoint(
  byte stepPin,
  byte dirPin,
  byte limitPin,
  byte homeDir,
  int backAngle,
  const char* name
) {
  Serial.print("Searching HOME: ");
  Serial.println(name);

  if (limitPressed(limitPin)) {
    Serial.println("ERROR: LIMIT ACTIVE");
    return false;
  }

  // Движение к концевику
  digitalWrite(dirPin, homeDir);
  delay(20);

  bool found = false;

  for (long i = 0; i < MAX_HOME_STEPS; i++) {
    if (stopRequested()) return false;

    if (limitPressed(limitPin)) {
      found = true;
      break;
    }

    unsigned int d = HOME_FAST;

    if (i < ACCEL_STEPS) {
      d = HOME_SLOW -
          (unsigned long)(HOME_SLOW - HOME_FAST)
          * i / ACCEL_STEPS;
    }

    motorStep(stepPin, d);
  }

  if (stopRequested()) return false;

  if (limitPressed(limitPin)) {
    found = true;
  }

  if (!found) {
    Serial.println("ERROR: HOME NOT FOUND");
    return false;
  }

  Serial.print("HOME FOUND: ");
  Serial.println(name);

  // Поворот обратно
  digitalWrite(dirPin, !homeDir);
  delay(20);

  Serial.print("BACK ANGLE: ");
  Serial.println(backAngle);

  if (!moveSmooth(
      stepPin,
      angleToSteps(backAngle))) {
    return false;
  }

  if (stopRequested()) return false;

  if (limitPressed(limitPin)) {
    Serial.println("ERROR: LIMIT STILL ACTIVE");
    return false;
  }

  Serial.print("DONE: ");
  Serial.println(name);

  return true;
}

// =======================================
// ТАЙМЕР МАГНИТА
// =======================================

void startMagnetTimer() {
  if (!magnetEnabled) return;

  magnetTimer = millis();
  waitingMagnetOff = true;

  Serial.println("SERVO REACHED 90");
  Serial.println("MAGNET OFF IN 5 SEC");
}

// =======================================
// СЕРВО ДОСТИГ ЗАДАННОГО УГЛА
// =======================================

void positionReached() {
  Serial.print("POSITION: ");
  Serial.println(currentAngle);

  if (cycleState == AUTO_DOWN) {
    magnetOn();

    grabTimer = millis();
    cycleState = AUTO_GRAB;

    Serial.println("GRABBING");
    return;
  }

  if (cycleState == AUTO_UP) {
    startMagnetTimer();

    cycleState = AUTO_WAIT;
    return;
  }

  if (cycleState == MANUAL) {
    if (currentAngle == SERVO_DOWN) {
      magnetOn();
    }
    else if (currentAngle == SERVO_UP) {
      startMagnetTimer();
    }
  }
}

// =======================================
// АВТОМАТИЧЕСКИЙ ЦИКЛ СЕРВО
// =======================================

void startCycle() {
  if (!servoEnabled) {
    Serial.println("SEND START FIRST");
    return;
  }

  magnetOff();

  cycleState = AUTO_DOWN;
  targetAngle = SERVO_DOWN;

  Serial.println("SERVO DOWN TO 145");

  if (currentAngle == targetAngle) {
    positionReached();
  }
}

// =======================================
// HOMING ДВУХ ШАГОВЫХ ДВИГАТЕЛЕЙ
// =======================================

void homeBoth() {
  stopped = false;
  homing = true;

  magnetOff();

  Serial.println("====================");
  Serial.println("START HOMING");
  Serial.println("====================");

  if (limitPressed(X_LIMIT) ||
      limitPressed(Z_LIMIT)) {
    Serial.println("ERROR: LIMIT ACTIVE");
    homing = false;
    return;
  }

  enableMotors();

  // ====================================
  // 1. ПЕРВЫЙ ДВИГАТЕЛЬ X
  // ====================================

  if (!homeJoint(
      X_STEP,
      X_DIR,
      X_LIMIT,
      X_HOME_DIR,
      X_ANGLE,
      "J1 X")) {

    disableMotors();
    homing = false;

    Serial.println("HOMING FAILED");
    return;
  }

  // ====================================
  // 2. ВТОРОЙ ДВИГАТЕЛЬ Z
  // ====================================

  if (!homeJoint(
      Z_STEP,
      Z_DIR,
      Z_LIMIT,
      Z_HOME_DIR,
      Z_ANGLE,
      "J2 Z")) {

    disableMotors();
    homing = false;

    Serial.println("HOMING FAILED");
    return;
  }

  disableMotors();
  homing = false;

  Serial.println("====================");
  Serial.println("HOMING COMPLETE");
  Serial.println("X = 188 degrees");
  Serial.println("Z = 120 degrees");
  Serial.println("====================");

  if (stopped) return;

  // После HOME запускаем захват
  startCycle();
}

// =======================================
// КОМАНДЫ
// =======================================

void executeCommand(const char* cmd) {

  // STOP
  if (strcmp(cmd, "STOP") == 0 ||
      strcmp(cmd, "S") == 0) {
    stopAll();
    return;
  }

  // START
  if (strcmp(cmd, "START") == 0) {

    if (!myServo.attached()) {
      myServo.write(currentAngle);
      myServo.attach(SERVO_PIN);
    }

    servoEnabled = true;
    stopped = false;

    Serial.println("SERVO ENABLED");
    return;
  }

  // HOME
  if (strcmp(cmd, "HOME") == 0 ||
      strcmp(cmd, "H") == 0) {

    if (!servoEnabled) {
      Serial.println("SEND START FIRST");
      return;
    }

    homeBoth();
    return;
  }

  // LIMITS
  if (strcmp(cmd, "LIMITS") == 0 ||
      strcmp(cmd, "L") == 0) {

    Serial.print("X LIMIT: ");
    Serial.println(
      limitPressed(X_LIMIT) ? "PRESSED" : "OPEN"
    );

    Serial.print("Z LIMIT: ");
    Serial.println(
      limitPressed(Z_LIMIT) ? "PRESSED" : "OPEN"
    );

    return;
  }

  if (!servoEnabled) {
    Serial.println("SEND START FIRST");
    return;
  }

  // CYCLE
  if (strcmp(cmd, "CYCLE") == 0) {
    startCycle();
    return;
  }

  // РУЧНОЕ УПРАВЛЕНИЕ СЕРВО
  if (cmd[0] == '\0') return;

  for (byte i = 0; cmd[i] != '\0'; i++) {
    if (cmd[i] < '0' || cmd[i] > '9') {
      Serial.println("INVALID COMMAND");
      return;
    }
  }

  long angle = atol(cmd);

  if (angle < 0 || angle > 180) {
    Serial.println("ANGLE OUT OF RANGE");
    return;
  }

  cycleState = MANUAL;
  waitingMagnetOff = false;

  targetAngle = (int)angle;

  Serial.print("MOVING TO ");
  Serial.println(targetAngle);

  if (currentAngle == targetAngle) {
    positionReached();
  }
}

// =======================================
// ЧТЕНИЕ SERIAL
// =======================================

void readSerial() {

  while (Serial.available()) {
    char c = Serial.read();

    if (c == '\n' || c == '\r') {
      if (commandIndex > 0) {

        commandBuffer[commandIndex] = '\0';

        executeCommand(commandBuffer);

        commandIndex = 0;
      }
    }
    else if (commandIndex <
             sizeof(commandBuffer) - 1) {

      if (c >= 'a' && c <= 'z') {
        c -= 32;
      }

      commandBuffer[commandIndex++] = c;
    }
    else {
      commandIndex = 0;
    }
  }
}

// =======================================
// ДВИЖЕНИЕ СЕРВОПРИВОДА
// =======================================

void updateServo() {
  if (!servoEnabled || homing) return;

  if (cycleState == AUTO_GRAB) {
    if (millis() - grabTimer >= GRAB_DELAY) {

      targetAngle = SERVO_UP;
      cycleState = AUTO_UP;

      Serial.println("SERVO UP TO 90");
    }

    return;
  }

  if (currentAngle == targetAngle) return;

  unsigned long now = millis();

  if (now - lastServoStep < SERVO_SPEED) {
    return;
  }

  lastServoStep = now;

  if (currentAngle < targetAngle) {
    currentAngle++;
  }
  else {
    currentAngle--;
  }

  myServo.write(currentAngle);

  if (currentAngle == targetAngle) {
    positionReached();
  }
}

// =======================================
// АВТОМАТИЧЕСКОЕ ВЫКЛЮЧЕНИЕ МАГНИТА
// =======================================

void updateMagnet() {
  if (!waitingMagnetOff) return;

  if (millis() - magnetTimer >= MAGNET_DELAY) {

    magnetOff();

    if (cycleState == AUTO_WAIT) {
      cycleState = MANUAL;
      Serial.println("CYCLE COMPLETE");
    }

    Serial.println("MAGNET TIMER FINISHED");
  }
}

// =======================================
// SETUP
// =======================================

void setup() {

  digitalWrite(MAGNET_PIN, MAGNET_OFF);
  pinMode(MAGNET_PIN, OUTPUT);

  digitalWrite(EN_PIN, HIGH);
  pinMode(EN_PIN, OUTPUT);

  // Шаговые двигатели
  pinMode(X_STEP, OUTPUT);
  pinMode(X_DIR, OUTPUT);

  pinMode(Z_STEP, OUTPUT);
  pinMode(Z_DIR, OUTPUT);

  // Концевики
  pinMode(X_LIMIT, INPUT_PULLUP);
  pinMode(Z_LIMIT, INPUT_PULLUP);

  digitalWrite(X_STEP, LOW);
  digitalWrite(Z_STEP, LOW);

  disableMotors();

  Serial.begin(115200);

  myServo.write(SERVO_UP);
  myServo.attach(SERVO_PIN);

  Serial.println("====================");
  Serial.println("SMART CHESS READY");
  Serial.println("====================");

  Serial.println("HOME - X FIRST, THEN Z");
  Serial.println("CYCLE - SERVO + MAGNET");
  Serial.println("145 - DOWN");
  Serial.println("90 - UP");
  Serial.println("LIMITS - CHECK ENDSTOPS");
  Serial.println("STOP - STOP ALL");
  Serial.println("START - ENABLE SERVO");
}

// =======================================
// LOOP
// =======================================

void loop() {
  readSerial();
  updateServo();
  updateMagnet();
}

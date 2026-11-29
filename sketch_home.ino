
#include <Arduino.h>

// ========================================
// SMART CHESS SCARA - TWO JOINT HOMING
// Arduino UNO + CNC Shield V3 + A4988
// ========================================

// J1 - двигатель Z
const byte Z_STEP = 4;
const byte Z_DIR = 7;
const byte Z_LIMIT = 11;

// J2 - двигатель X
const byte X_STEP = 2;
const byte X_DIR = 5;
const byte X_LIMIT = 9;

// Общий ENABLE для двух драйверов
const byte EN_PIN = 8;

// ========================================
// НАСТРОЙКИ МЕХАНИКИ
// ========================================

// NEMA17: 200 шагов/оборот
const long MOTOR_STEPS = 200;

// MS1 + MS2: 1/8 шага
const long MICROSTEPS = 8;

// Передача 1:3
const long REDUCTION = 3;

// Импульсы на 360 градусов рычага
const long STEPS_REV =
    MOTOR_STEPS * MICROSTEPS * REDUCTION;

// Максимальный поиск HOME (360 градусов)
const long MAX_HOME_STEPS = STEPS_REV;

// Разные углы отхода
const int Z_ANGLE = 120;
const int X_ANGLE = 188;

// Число импульсов с округлением
const long Z_MOVE_STEPS =
    (STEPS_REV * Z_ANGLE + 180) / 360;

const long X_MOVE_STEPS =
    (STEPS_REV * X_ANGLE + 180) / 360;

// ========================================
// НАПРАВЛЕНИЯ
// ========================================

// Оставляем направления из предыдущей версии
const byte Z_HOME_DIR = HIGH;
const byte X_HOME_DIR = LOW;

// Нажатый концевик выдаёт LOW
const byte LIMIT_ACTIVE = LOW;

// ========================================
// СКОРОСТЬ
// Меньше число = быстрее
// ========================================

const unsigned int HOME_SLOW = 3500;
const unsigned int HOME_FAST = 1200;

const unsigned int MOVE_SLOW = 3000;
const unsigned int MOVE_FAST = 800;

// Длина разгона и торможения
const long ACCEL_STEPS = 300;

// ========================================
// НИЗКОУРОВНЕВОЕ УПРАВЛЕНИЕ
// ========================================

void enableMotors() {
  digitalWrite(EN_PIN, LOW);
  delay(20);
}

void disableMotors() {
  digitalWrite(EN_PIN, HIGH);
}

void motorStep(byte stepPin, unsigned int d) {
  digitalWrite(stepPin, HIGH);
  delayMicroseconds(d);

  digitalWrite(stepPin, LOW);
  delayMicroseconds(d);
}

bool limitPressed(byte limitPin) {
  if (digitalRead(limitPin) != LIMIT_ACTIVE) {
    return false;
  }

  delay(5);
  return digitalRead(limitPin) == LIMIT_ACTIVE;
}

// Команда s останавливает выполнение
bool stopRequested() {
  while (Serial.available()) {
    char c = Serial.read();

    if (c == 's' || c == 'S') {
      Serial.println("STOP REQUESTED");
      return true;
    }
  }
  return false;
}

// ========================================
// ПЛАВНЫЙ ПОВОРОТ
// ========================================

bool moveSmooth(
  byte stepPin,
  long steps,
  unsigned int slow,
  unsigned int fast
) {
  long ramp = ACCEL_STEPS;

  if (steps < 2 * ramp) {
    ramp = steps / 2;
  }

  for (long i = 0; i < steps; i++) {

    if (stopRequested()) {
      return false;
    }

    long progress;

    if (i < ramp) {
      progress = i;
    }
    else if (i >= steps - ramp) {
      progress = steps - 1 - i;
    }
    else {
      progress = ramp;
    }

    unsigned int d = slow;

    if (ramp > 0) {
      d = slow -
          (unsigned long)(slow - fast) *
          progress / ramp;
    }

    motorStep(stepPin, d);
  }

  return true;
}

// ========================================
// HOMING ОДНОГО СУСТАВА
// ========================================

bool homeJoint(
  byte stepPin,
  byte dirPin,
  byte limitPin,
  byte homeDirection,
  long moveStepsCount,
  int moveAngle,
  const char* jointName
) {
  Serial.print("Searching HOME: ");
  Serial.println(jointName);

  if (limitPressed(limitPin)) {
    Serial.println("ERROR: Limit already active");
    return false;
  }

  // Движение в сторону HOME
  digitalWrite(dirPin, homeDirection);
  delay(20);

  bool found = false;

  // Поиск концевика, максимум 360 градусов
  for (long i = 0; i < MAX_HOME_STEPS; i++) {

    if (stopRequested()) {
      return false;
    }

    if (limitPressed(limitPin)) {
      found = true;
      break;
    }

    // Разгон при поиске
    unsigned int d = HOME_FAST;

    if (i < ACCEL_STEPS) {
      d = HOME_SLOW -
          (unsigned long)(HOME_SLOW - HOME_FAST) *
          i / ACCEL_STEPS;
    }

    motorStep(stepPin, d);
  }

  // Проверка после последнего импульса
  if (limitPressed(limitPin)) {
    found = true;
  }

  if (!found) {
    Serial.print("ERROR: HOME not found: ");
    Serial.println(jointName);
    return false;
  }

  Serial.print("HOME FOUND: ");
  Serial.println(jointName);

  // Обратное направление
  digitalWrite(dirPin, !homeDirection);
  delay(20);

  Serial.print("Moving away: ");
  Serial.print(jointName);
  Serial.print(" -> ");
  Serial.print(moveAngle);
  Serial.println(" degrees");

  // Поворот на индивидуальный угол
  if (!moveSmooth(
      stepPin,
      moveStepsCount,
      MOVE_SLOW,
      MOVE_FAST)) {
    return false;
  }

  // Проверяем, что концевик отпущен
  if (limitPressed(limitPin)) {
    Serial.println("ERROR: Limit still pressed");
    return false;
  }

  Serial.print("DONE: ");
  Serial.println(jointName);

  return true;
}

// ========================================
// HOMING ДВУХ СУСТАВОВ
// ========================================

void homeBoth() {

  Serial.println("Starting SCARA homing...");

  if (limitPressed(Z_LIMIT) ||
      limitPressed(X_LIMIT)) {
    Serial.println("ERROR: Limit already active");
    return;
  }

  enableMotors();

  // Сначала J1 - Z
  if (!homeJoint(
      Z_STEP,
      Z_DIR,
      Z_LIMIT,
      Z_HOME_DIR,
      Z_MOVE_STEPS,
      Z_ANGLE,
      "J1 Z")) {

    disableMotors();
    Serial.println("HOMING FAILED");
    return;
  }

  // Затем J2 - X
  if (!homeJoint(
      X_STEP,
      X_DIR,
      X_LIMIT,
      X_HOME_DIR,
      X_MOVE_STEPS,
      X_ANGLE,
      "J2 X")) {

    disableMotors();
    Serial.println("HOMING FAILED");
    return;
  }

  disableMotors();

  Serial.println("======================");
  Serial.println("BOTH JOINTS READY!");
  Serial.println("J1 Z: 90 degrees");
  Serial.println("J2 X: 180 degrees");
  Serial.println("======================");
}

// ========================================
// SETUP
// ========================================

void setup() {
  Serial.begin(115200);

  pinMode(Z_STEP, OUTPUT);
  pinMode(Z_DIR, OUTPUT);
  pinMode(Z_LIMIT, INPUT_PULLUP);

  pinMode(X_STEP, OUTPUT);
  pinMode(X_DIR, OUTPUT);
  pinMode(X_LIMIT, INPUT_PULLUP);

  pinMode(EN_PIN, OUTPUT);

  digitalWrite(Z_STEP, LOW);
  digitalWrite(X_STEP, LOW);

  disableMotors();

  Serial.println("SMART CHESS SCARA");
  Serial.println("Microstepping: 1/8");
  Serial.println("Reduction: 1:3");
  Serial.println("Max HOME: 360 degrees");
  Serial.println("J1 Z after HOME: 90 degrees");
  Serial.println("J2 X after HOME: 180 degrees");
  Serial.println("h - start homing");
  Serial.println("s - stop");
}

// ========================================
// LOOP
// ========================================

void loop() {
  if (Serial.available()) {
    char command = Serial.read();

    if (command == 'h' || command == 'H') {
      homeBoth();
    }
  }
}

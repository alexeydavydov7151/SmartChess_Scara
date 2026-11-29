
#include <Arduino.h>
#include <Servo.h>
#include <string.h>
#include <stdlib.h>

// ====================================
// SMART CHESS
// MG995 + ELECTROMAGNET
// Arduino UNO + CNC Shield V3
// ====================================

// ПОДКЛЮЧЕНИЕ
const byte SERVO_PIN = 12;   // SpnEn
const byte MAGNET_PIN = 11;  // Z+

Servo myServo;

// ====================================
// УГЛЫ СЕРВОПРИВОДА
// ====================================

const int SERVO_UP = 90;     // Поднято
const int SERVO_DOWN = 145;  // Касание шашки

// ====================================
// НАСТРОЙКИ ВРЕМЕНИ
// ====================================

// Скорость движения серво
// Больше число = медленнее
const unsigned long SERVO_SPEED = 25;

// Пауза после включения магнита
// перед автоматическим подъёмом
const unsigned long GRAB_DELAY = 500;

// Магнит выключится через 5 секунд
// ПОСЛЕ достижения угла 90
const unsigned long MAGNET_DELAY = 5000;

// ====================================
// НАСТРОЙКИ MOSFET
// ====================================

const byte MAGNET_ON = HIGH;
const byte MAGNET_OFF = LOW;

// ====================================
// ПЕРЕМЕННЫЕ
// ====================================

int currentAngle = SERVO_UP;
int targetAngle = SERVO_UP;

unsigned long lastServoStep = 0;
unsigned long magnetTimer = 0;
unsigned long grabTimer = 0;

bool servoEnabled = true;
bool magnetEnabled = false;
bool waitingMagnetOff = false;

// ====================================
// СОСТОЯНИЯ АВТОМАТИЧЕСКОГО ЦИКЛА
// ====================================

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

// ====================================
// УПРАВЛЕНИЕ ЭЛЕКТРОМАГНИТОМ
// ====================================

void magnetOn() {

  // Отменяем предыдущее выключение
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

// ====================================
// ЗАПУСК ТАЙМЕРА ВЫКЛЮЧЕНИЯ
// ====================================

void startMagnetTimer() {

  // Запускаем только если магнит включён
  if (!magnetEnabled) {
    return;
  }

  magnetTimer = millis();
  waitingMagnetOff = true;

  Serial.println("SERVO REACHED 90");
  Serial.println("MAGNET OFF AFTER 5 SEC");
}

// ====================================
// ОСТАНОВКА
// ====================================

void stopAll() {

  cycleState = MANUAL;

  targetAngle = currentAngle;

  magnetOff();

  if (myServo.attached()) {
    myServo.detach();
  }

  servoEnabled = false;

  Serial.println("!!! STOP !!!");
  Serial.println("SERVO SIGNAL DISABLED");
}

// ====================================
// ОБРАБОТКА ДОСТИЖЕНИЯ УГЛА
// ====================================

void positionReached() {

  Serial.print("POSITION: ");
  Serial.println(currentAngle);

  // Автоматическое опускание завершено
  if (cycleState == AUTO_DOWN) {

    magnetOn();

    grabTimer = millis();
    cycleState = AUTO_GRAB;

    Serial.println("GRABBING CHECKER");
    return;
  }

  // Автоматическое поднятие завершено
  if (cycleState == AUTO_UP) {

    startMagnetTimer();

    cycleState = AUTO_WAIT;
    return;
  }

  // Ручное управление
  if (cycleState == MANUAL) {

    // Достигли шашки — включаем магнит
    if (currentAngle == SERVO_DOWN) {
      magnetOn();
    }

    // Поднялись — ждём 5 секунд
    else if (currentAngle == SERVO_UP) {
      startMagnetTimer();
    }
  }
}

// ====================================
// ОБРАБОТКА КОМАНД
// ====================================

void executeCommand(const char* cmd) {

  // ---------- STOP ----------

  if (strcmp(cmd, "STOP") == 0) {

    stopAll();
    return;
  }

  // ---------- START ----------

  if (strcmp(cmd, "START") == 0) {

    if (!myServo.attached()) {
      myServo.write(currentAngle);
      myServo.attach(SERVO_PIN);
    }

    servoEnabled = true;

    Serial.println("SERVO ENABLED");
    return;
  }

  if (!servoEnabled) {
    Serial.println("SEND START FIRST");
    return;
  }

  // ---------- AUTO CYCLE ----------

  if (strcmp(cmd, "CYCLE") == 0) {

    magnetOff();

    cycleState = AUTO_DOWN;
    targetAngle = SERVO_DOWN;

    Serial.println("AUTO CYCLE STARTED");
    Serial.println("SERVO DOWN TO 145");

    if (currentAngle == targetAngle) {
      positionReached();
    }

    return;
  }

  // ---------- УГОЛ ----------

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

  // Переходим в ручное управление
  cycleState = MANUAL;

  // Отменяем предыдущий таймер выключения
  // при поступлении новой команды
  waitingMagnetOff = false;

  targetAngle = (int)angle;

  Serial.print("MOVING TO ");
  Serial.println(targetAngle);

  if (currentAngle == targetAngle) {
    positionReached();
  }
}

// ====================================
// ЧТЕНИЕ SERIAL
// ====================================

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

// ====================================
// ПЛАВНОЕ ДВИЖЕНИЕ СЕРВОПРИВОДА
// ====================================

void updateServo() {

  if (!servoEnabled) return;

  // Пауза перед автоматическим подъёмом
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

// ====================================
// ТАЙМЕР ЭЛЕКТРОМАГНИТА
// ====================================

void updateMagnet() {

  if (!waitingMagnetOff) {
    return;
  }

  if (millis() - magnetTimer >= MAGNET_DELAY) {

    magnetOff();

    if (cycleState == AUTO_WAIT) {
      cycleState = MANUAL;
      Serial.println("AUTO CYCLE COMPLETE");
    }

    Serial.println("5 SECONDS PASSED");
  }
}

// ====================================
// SETUP
// ====================================

void setup() {

  // Сначала выключаем магнит
  digitalWrite(MAGNET_PIN, MAGNET_OFF);
  pinMode(MAGNET_PIN, OUTPUT);

  Serial.begin(115200);

  // Начальное положение MG995
  myServo.write(SERVO_UP);
  myServo.attach(SERVO_PIN);

  Serial.println("====================");
  Serial.println("SMART CHESS READY");
  Serial.println("====================");

  Serial.println("90 - SERVO UP");
  Serial.println("145 - SERVO DOWN + MAGNET ON");
  Serial.println("CYCLE - AUTOMATIC CYCLE");
  Serial.println("STOP - STOP ALL");
  Serial.println("START - ENABLE SERVO");

  Serial.println("====================");
}

// ====================================
// LOOP
// ====================================

void loop() {

  readSerial();

  updateServo();

  updateMagnet();
}

#include <EnableInterrupt.h>
#include <Arduino.h>
#include <stdint.h>
#include <avr/sleep.h>
#include <avr/power.h>
#include <EEPROM.h>

// ========== ПИНЫ ==========
#define IL 19                    // Сигнал освещения (HIGH = свет включён)
#define PR_OPEN A11              // Кнопка открыть (HIGH = нажата)
#define LEV_GLOS A8              // Кнопка закрыть (HIGH = нажата)
#define Dat_DVEREI 18            // Датчик двери (LOW = открыта)
#define Dat_OPEN A9              // Датчик открыто до конца (LOW = сработал)
#define Dat_GLOS A10             // Датчик закрыто до конца (LOW = сработал)

// Светодиоды тахометра
#define MOSFET_kras_tax 11
#define MOSFET_jelt_tax 10
#define MOSFET_zel_2_tax 9
#define MOSFET_zel_1_tax 8

// Светодиоды спидометра
#define MOSFET_zel_2_spid 7
#define MOSFET_strelki 6
#define MOSFET_benzin 5
#define MOSFET_zel_1_spid 4
#define MOSFET_kras_spid 3
#define MOSFET_jelt_spid 2

// Прочие выходы
#define MOSFET_sidenia 13
#define REL_log 24
#define MOSFET_Beli_Klimat 45
#define MOSFET_Zel_Klimat 46
#define MOSFET_motor 12
#define RELE_OPEN 22
#define RELE_GLOS 26

const int Zum = 44;

// ========== АДРЕС EEPROM ==========
#define EE_ADDR_MAX_BRIGHTNESS 0

// ========== ПЕРЕМЕННЫЕ ==========
bool illuminationState = false;
bool doorState = false;
unsigned long doorOpenTime = 0;
bool doorLightsOn = false;
bool doorTimerRunning = false;

// Флаги прерываний
volatile bool ilFlag = false;
volatile bool doorFlag = false;
volatile bool prOpenFlag = false;
volatile bool levGlosFlag = false;
volatile bool datOpenFlag = false;
volatile bool datGlosFlag = false;

// Переменные для мотора
bool motorMoving = false;
bool motorOpening = false;
unsigned long motorRampStartTime = 0;
int motorRampStage = 0; // 0=разгон, 1=движение
unsigned long forceStartTime = 0;

// Переменные для кнопок
bool buttonOpenPressed = false;
bool buttonClosePressed = false;

// Переменные для регулировки яркости
bool brightnessCalibrationMode = false;
unsigned long calibrationStartTime = 0;
int currentMaxBrightness = 255;
bool calibrationActive = false;
bool calibrationFixed = false;

// Сохранённая предельная яркость
int savedMaxBrightness = 255;

// Таймеры
unsigned long lastMainLoopTime = 0;
const unsigned long mainLoopInterval = 50;
unsigned long lastActivityTime = 0;
const unsigned long sleepTimeout = 10000;

// ========== ВСЕ СВЕТОДИОДЫ ==========
const int allLeds[] = {
    MOSFET_zel_1_tax, MOSFET_zel_1_spid, MOSFET_Zel_Klimat,
    MOSFET_zel_2_tax, MOSFET_zel_2_spid,
    MOSFET_jelt_tax, MOSFET_jelt_spid,
    MOSFET_kras_tax, MOSFET_kras_spid,
    MOSFET_Beli_Klimat, MOSFET_benzin, MOSFET_strelki
};
const int allLedsSize = 12;

// Группы для последовательного розжига/гашения
const int group1[] = {MOSFET_zel_1_tax, MOSFET_zel_1_spid, MOSFET_Zel_Klimat};
const int group1Size = 3;

const int group2[] = {MOSFET_zel_2_tax, MOSFET_zel_2_spid};
const int group2Size = 2;

const int yellowGroup[] = {MOSFET_jelt_tax, MOSFET_jelt_spid};
const int yellowSize = 2;

const int redGroup[] = {MOSFET_kras_tax, MOSFET_kras_spid};
const int redSize = 2;

const int group4[] = {MOSFET_Beli_Klimat, MOSFET_benzin, MOSFET_strelki};
const int group4Size = 3;

// ========== ФУНКЦИИ ПРЕРЫВАНИЙ ==========
void onIL() { ilFlag = true; }
void onDoor() { doorFlag = true; }
void onPROpen() { prOpenFlag = true; }
void onLevGlos() { levGlosFlag = true; }
void onDatOpen() { datOpenFlag = true; }
void onDatGlos() { datGlosFlag = true; }

// ========== ЗАГРУЗКА/СОХРАНЕНИЕ ==========
void loadBrightnessFromEEPROM() {
    savedMaxBrightness = EEPROM.read(EE_ADDR_MAX_BRIGHTNESS);
    if (savedMaxBrightness < 10 || savedMaxBrightness > 255) {
        savedMaxBrightness = 255;
    }
    currentMaxBrightness = savedMaxBrightness;
    Serial.print("Loaded max brightness: ");
    Serial.println(savedMaxBrightness);
}

void saveBrightnessToEEPROM() {
    EEPROM.write(EE_ADDR_MAX_BRIGHTNESS, savedMaxBrightness);
    Serial.print("Saved max brightness: ");
    Serial.println(savedMaxBrightness);
}

// ========== УПРАВЛЕНИЕ СВЕТОДИОДАМИ ==========
void setLedBrightness(int pin, int brightness) {
    int finalBrightness = map(brightness, 0, 255, 0, currentMaxBrightness);
    if (finalBrightness > 255) finalBrightness = 255;
    if (finalBrightness < 0) finalBrightness = 0;
    analogWrite(pin, finalBrightness);
}

void setGroupBrightness(const int pins[], int size, int brightness) {
    for (int i = 0; i < size; i++) {
        setLedBrightness(pins[i], brightness);
    }
}

void smoothGroupOn(const int pins[], int size, unsigned long duration) {
    unsigned long startTime = millis();
    while (millis() - startTime < duration) {
        int brightness = map(millis() - startTime, 0, duration, 0, 255);
        setGroupBrightness(pins, size, brightness);
        delay(5);
    }
    setGroupBrightness(pins, size, 255);
}

void smoothGroupOff(const int pins[], int size, unsigned long duration) {
    unsigned long startTime = millis();
    while (millis() - startTime < duration) {
        int brightness = map(millis() - startTime, 0, duration, 255, 0);
        setGroupBrightness(pins, size, brightness);
        delay(5);
    }
    setGroupBrightness(pins, size, 0);
}

void allLightsSmoothOn() {
    Serial.println("Плавный розжиг групп");
    smoothGroupOn(group1, group1Size, 1000);
    delay(100);
    smoothGroupOn(group2, group2Size, 1000);
    delay(100);
    smoothGroupOn(yellowGroup, yellowSize, 1000);
    delay(100);
    smoothGroupOn(redGroup, redSize, 1000);
    delay(100);
    smoothGroupOn(group4, group4Size, 1000);
    smoothOn(MOSFET_sidenia, 1000);
}

void allLightsSmoothOff() {
    Serial.println("Плавное гашение групп (по очереди)");
    smoothGroupOff(group4, group4Size, 1000);
    delay(100);
    smoothGroupOff(redGroup, redSize, 1000);
    delay(100);
    smoothGroupOff(yellowGroup, yellowSize, 1000);
    delay(100);
    smoothGroupOff(group2, group2Size, 1000);
    delay(100);
    smoothGroupOff(group1, group1Size, 1000);
    smoothOff(MOSFET_sidenia, 1000);
}

void allLightsOff() {
    for (int i = 0; i < allLedsSize; i++) {
        analogWrite(allLeds[i], 0);
    }
    analogWrite(MOSFET_sidenia, 0);
}

void smoothOn(int pin, unsigned long duration) {
    unsigned long startTime = millis();
    while (millis() - startTime < duration) {
        int brightness = map(millis() - startTime, 0, duration, 0, 255);
        setLedBrightness(pin, brightness);
        delay(5);
    }
    setLedBrightness(pin, 255);
}

void smoothOff(int pin, unsigned long duration) {
    unsigned long startTime = millis();
    while (millis() - startTime < duration) {
        int brightness = map(millis() - startTime, 0, duration, 255, 0);
        setLedBrightness(pin, brightness);
        delay(5);
    }
    setLedBrightness(pin, 0);
}

// ========== ЗВУК ==========
void playBeep(int type) {
    switch(type) {
        case 1: // Открыто
            tone(Zum, 2000, 150);
            delay(100);
            tone(Zum, 2500, 150);
            break;
        case 2: // Закрыто
            tone(Zum, 2500, 150);
            delay(100);
            tone(Zum, 2000, 150);
            break;
        case 3: // Вход в режим
            tone(Zum, 1000, 200);
            delay(200);
            tone(Zum, 1500, 300);
            break;
        case 4: // Сохранение
            tone(Zum, 2000, 100);
            delay(100);
            tone(Zum, 2500, 200);
            break;
        case 5: // Выход
            tone(Zum, 800, 300);
            break;
    }
}

// ========== МОТОР ==========
void updateMotor() {
    if (!motorMoving) return;
    
    unsigned long now = millis();
    
    if (motorRampStage == 0) {
        unsigned long elapsed = now - motorRampStartTime;
        if (elapsed >= 1500) {
            analogWrite(MOSFET_motor, 255);
            motorRampStage = 1;
            forceStartTime = now;
        } else {
            int speed = map(elapsed, 0, 1500, 50, 255);
            analogWrite(MOSFET_motor, speed);
        }
    }
    else if (motorRampStage == 1) {
        bool sensorTriggered = false;
        
        if (motorOpening) {
            if (digitalRead(Dat_OPEN) == LOW) {
                sensorTriggered = true;
                playBeep(1);
            }
        } else {
            if (digitalRead(Dat_GLOS) == LOW) {
                sensorTriggered = true;
                playBeep(2);
            }
        }
        
        if (sensorTriggered) {
            analogWrite(MOSFET_motor, 0);
            digitalWrite(motorOpening ? RELE_OPEN : RELE_GLOS, LOW);
            motorMoving = false;
            motorRampStage = 0;
            return;
        }
        
        if (!motorOpening && !brightnessCalibrationMode && (now - forceStartTime) > 10000) {
            motorMoving = false;
            analogWrite(MOSFET_motor, 0);
            digitalWrite(RELE_GLOS, LOW);
            
            allLightsSmoothOn();
            brightnessCalibrationMode = true;
            calibrationActive = true;
            calibrationFixed = false;
            calibrationStartTime = now;
            currentMaxBrightness = savedMaxBrightness;
            playBeep(3);
        }
    }
}

void startMotor(bool open) {
    if (motorMoving || brightnessCalibrationMode) return;
    
    motorMoving = true;
    motorOpening = open;
    motorRampStage = 0;
    motorRampStartTime = millis();
    
    if (open) {
        digitalWrite(RELE_OPEN, HIGH);
        digitalWrite(RELE_GLOS, LOW);
    } else {
        digitalWrite(RELE_GLOS, HIGH);
        digitalWrite(RELE_OPEN, LOW);
    }
}

// ========== РЕГУЛИРОВКА ЯРКОСТИ ==========
void updateBrightnessCalibration() {
    if (!brightnessCalibrationMode) return;
    
    unsigned long now = millis();
    
    if (!calibrationActive && calibrationFixed) {
        savedMaxBrightness = currentMaxBrightness;
        saveBrightnessToEEPROM();
        brightnessCalibrationMode = false;
        calibrationFixed = false;
        allLightsSmoothOff();
        playBeep(5);
        return;
    }
    
    if (calibrationActive) {
        unsigned long elapsed = now - calibrationStartTime;
        int period = 3000;
        int modTime = elapsed % period;
        
        if (modTime < period / 2) {
            currentMaxBrightness = map(modTime, 0, period / 2, 0, 255);
        } else {
            currentMaxBrightness = map(modTime, period / 2, period, 255, 0);
        }
        
        for (int i = 0; i < allLedsSize; i++) {
            setLedBrightness(allLeds[i], 255);
        }
        setLedBrightness(MOSFET_sidenia, 255);
    }
}

// ========== ДВЕРЬ ==========
void doorLightsOnSequence() {
    smoothOn(MOSFET_sidenia, 1000);
    delay(500);
    digitalWrite(REL_log, HIGH);
    doorLightsOn = true;
    doorTimerRunning = true;
    doorOpenTime = millis();
}

void doorLightsOffSequence() {
    smoothOff(MOSFET_sidenia, 1000);
    digitalWrite(REL_log, LOW);
    doorLightsOn = false;
    doorTimerRunning = false;
}

// ========== ЭНЕРГОСБЕРЕЖЕНИЕ ==========
void goToSleep() {
    power_adc_disable();
    power_timer1_disable();
    power_timer2_disable();
    power_timer3_disable();
    power_timer4_disable();
    power_usart0_disable();
    power_usart1_disable();
    power_usart2_disable();
    power_usart3_disable();
    power_twi_disable();
    
    enableInterrupt(IL, onIL, CHANGE);
    enableInterrupt(Dat_DVEREI, onDoor, CHANGE);
    enableInterrupt(PR_OPEN, onPROpen, RISING);
    enableInterrupt(LEV_GLOS, onLevGlos, RISING);
    
    set_sleep_mode(SLEEP_MODE_PWR_DOWN);
    sleep_enable();
    sleep_mode();
    
    sleep_disable();
    power_all_enable();
    disableInterrupt(IL);
    disableInterrupt(Dat_DVEREI);
    disableInterrupt(PR_OPEN);
    disableInterrupt(LEV_GLOS);
}

// ========== ОБРАБОТКА ПРЕРЫВАНИЙ ==========
void handleInterrupts() {
    if (ilFlag) {
        ilFlag = false;
        bool currentIL = digitalRead(IL); // HIGH = свет включён
        
        if (currentIL && !illuminationState) {
            currentMaxBrightness = savedMaxBrightness;
            allLightsSmoothOn();
            tone(Zum, 1000, 200);
        } 
        else if (!currentIL && illuminationState) {
            allLightsSmoothOff(); // Медленное гашение по очереди
            tone(Zum, 800, 150);
        }
        illuminationState = currentIL;
        lastActivityTime = millis();
    }
    
    if (doorFlag) {
        doorFlag = false;
        bool currentDoor = (digitalRead(Dat_DVEREI) == LOW); // LOW = дверь открыта
        
        if (currentDoor && !doorState) {
            doorLightsOnSequence();
        } 
        else if (!currentDoor && doorState) {
            doorLightsOffSequence();
        }
        doorState = currentDoor;
        lastActivityTime = millis();
    }
    
    // Кнопка открыть (HIGH = нажата)
    if (prOpenFlag) {
        prOpenFlag = false;
        bool pressed = (digitalRead(PR_OPEN) == HIGH);
        
        if (pressed && !buttonOpenPressed) {
            buttonOpenPressed = true;
            if (!brightnessCalibrationMode) startMotor(true);
            lastActivityTime = millis();
        } 
        else if (!pressed && buttonOpenPressed) {
            buttonOpenPressed = false;
            if (motorMoving && motorOpening) {
                analogWrite(MOSFET_motor, 0);
                digitalWrite(RELE_OPEN, LOW);
                motorMoving = false;
                tone(Zum, 800, 100);
            }
        }
    }
    
    // Кнопка закрыть (HIGH = нажата)
    if (levGlosFlag) {
        levGlosFlag = false;
        bool pressed = (digitalRead(LEV_GLOS) == HIGH);
        
        if (pressed && !buttonClosePressed) {
            buttonClosePressed = true;
            
            if (brightnessCalibrationMode && calibrationActive) {
                calibrationActive = false;
                calibrationFixed = true;
                playBeep(4);
            } 
            else if (!brightnessCalibrationMode) {
                startMotor(false);
            }
            lastActivityTime = millis();
        } 
        else if (!pressed && buttonClosePressed) {
            buttonClosePressed = false;
            
            if (motorMoving && !motorOpening) {
                analogWrite(MOSFET_motor, 0);
                digitalWrite(RELE_GLOS, LOW);
                motorMoving = false;
                tone(Zum, 800, 100);
            }
        }
    }
    
    // Датчики (LOW = сработал)
    if (datOpenFlag) {
        datOpenFlag = false;
        bool triggered = (digitalRead(Dat_OPEN) == LOW);
        
        if (triggered && motorMoving && motorOpening) {
            analogWrite(MOSFET_motor, 0);
            digitalWrite(RELE_OPEN, LOW);
            motorMoving = false;
            playBeep(1);
        }
    }
    
    if (datGlosFlag) {
        datGlosFlag = false;
        bool triggered = (digitalRead(Dat_GLOS) == LOW);
        
        if (triggered && motorMoving && !motorOpening) {
            analogWrite(MOSFET_motor, 0);
            digitalWrite(RELE_GLOS, LOW);
            motorMoving = false;
            playBeep(2);
        }
    }
}

// ========== ТАЙМЕРЫ ==========
void updateDoorTimer() {
    if (doorTimerRunning && doorState && (millis() - doorOpenTime >= 180000)) {
        doorLightsOffSequence();
    }
}

void updatePowerSaving() {
    if (!illuminationState && !doorLightsOn && !motorMoving && !brightnessCalibrationMode) {
        if (millis() - lastActivityTime > sleepTimeout) {
            delay(10);
            goToSleep();
            lastActivityTime = millis();
        }
    } else {
        lastActivityTime = millis();
    }
}

// ========== SETUP ==========
void setup() {
    Serial.begin(9600);
    
    pinMode(IL, INPUT);
    pinMode(PR_OPEN, INPUT);
    pinMode(LEV_GLOS, INPUT);
    pinMode(Dat_DVEREI, INPUT_PULLUP);
    pinMode(Dat_OPEN, INPUT_PULLUP);
    pinMode(Dat_GLOS, INPUT_PULLUP);
    
    for (int i = 0; i < allLedsSize; i++) {
        pinMode(allLeds[i], OUTPUT);
    }
    pinMode(MOSFET_sidenia, OUTPUT);
    pinMode(REL_log, OUTPUT);
    pinMode(MOSFET_motor, OUTPUT);
    pinMode(RELE_OPEN, OUTPUT);
    pinMode(RELE_GLOS, OUTPUT);
    pinMode(Zum, OUTPUT);
    
    allLightsOff();
    digitalWrite(REL_log, LOW);
    digitalWrite(MOSFET_motor, LOW);
    digitalWrite(RELE_OPEN, LOW);
    digitalWrite(RELE_GLOS, LOW);
    
    loadBrightnessFromEEPROM();
    currentMaxBrightness = savedMaxBrightness;
    
    enableInterrupt(IL, onIL, CHANGE);
    enableInterrupt(Dat_DVEREI, onDoor, CHANGE);
    enableInterrupt(PR_OPEN, onPROpen, CHANGE);
    enableInterrupt(LEV_GLOS, onLevGlos, CHANGE);
    enableInterrupt(Dat_OPEN, onDatOpen, CHANGE);
    enableInterrupt(Dat_GLOS, onDatGlos, CHANGE);
    
    illuminationState = (digitalRead(IL) == HIGH);
    doorState = (digitalRead(Dat_DVEREI) == LOW);
    
    if (doorState) doorLightsOnSequence();
    
    lastActivityTime = millis();
    Serial.println("HONDA System Ready");
}

// ========== LOOP ==========
void loop() {
    if (millis() - lastMainLoopTime >= mainLoopInterval) {
        lastMainLoopTime = millis();
        
        handleInterrupts();
        updateMotor();
        updateBrightnessCalibration();
        updateDoorTimer();
        updatePowerSaving();
    }
}

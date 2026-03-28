#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <I2S.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <Adafruit_BME280.h>
#include "MAX30105.h"
#include "heartRate.h"

// --- CREAZIONE OGGETTO MICROFONO RP2040 ---
I2S i2s(INPUT);

// --- PIN DISPLAY (SPI1) ---
#define TFT_SCLK 14
#define TFT_MOSI 15
#define TFT_CS 13
#define TFT_RST 12
#define TFT_DC 11

// --- PIN SENSORI & CONTROLLI ---
#define PIN_SDA 4
#define PIN_SCL 5
#define PIN_UV 26
#define BTN_NEXT 0
#define BTN_SEL 6

// --- PIN MICROFONO I2S ---
#define I2S_SCK 1
#define I2S_WS 2
#define I2S_SD 3

// --- OGGETTI ---
Adafruit_ST7789 tft = Adafruit_ST7789(&SPI1, TFT_CS, TFT_DC, TFT_RST);
Adafruit_BME280 bme;
MAX30105 particleSensor;

// --- VARIABILI CONDIVISE ---
volatile float temp = 0.0, hum = 0.0, press = 0.0;
volatile float uvIndex = 0.0;
volatile unsigned long uptimeSec = 0;

// Variabili Cardio & SpO2
volatile long irValue = 0;
volatile long redValue = 0;
volatile int beatAvg = 0;
volatile int spo2 = 0;
volatile int bioProgress = 0;    // Da 0 a 100% per la barra di caricamento
volatile bool bioLocked = false; // Blocca la lettura quando è 100%
long lastBeat = 0;
int beatsCounted = 0;

// Variabili Microfono
volatile float decibel = 0.0;
// *** TARATURA DECIBEL: Se leggi 70 e l'app dice 26, imposta l'offset a -44.0 ***
const float OFFSET_DB = -30.0;

// --- GESTIONE UI ---
int currentPage = 0;
const int maxPages = 6;
bool pageChanged = true;
unsigned long lastBtnPress = 0;

// ==========================================
// CORE 0: GESTIONE DISPLAY E PULSANTI
// ==========================================
void setup()
{
  Serial.begin(115200);
  pinMode(BTN_NEXT, INPUT_PULLUP);
  pinMode(BTN_SEL, INPUT_PULLUP);

  SPI1.setSCK(TFT_SCLK);
  SPI1.setTX(TFT_MOSI);
  SPI1.begin();

  tft.init(240, 280);
  tft.setRotation(2);
  tft.fillScreen(ST77XX_BLACK);

  tft.setTextColor(ST77XX_GREEN);
  tft.setTextSize(2);
  tft.setCursor(10, 100);
  tft.println("CYBER-TOOL V3");
  tft.println("Calibrazione...");
  delay(2000);
}

void loop()
{
  if (digitalRead(BTN_NEXT) == LOW)
  {
    if (millis() - lastBtnPress > 300)
    {
      currentPage = (currentPage + 1) % maxPages;
      pageChanged = true;
      lastBtnPress = millis();
    }
  }

  if (pageChanged)
  {
    tft.fillScreen(ST77XX_BLACK);
    pageChanged = false;
  }

  uptimeSec = millis() / 1000;
  tft.setTextSize(2);

  switch (currentPage)
  {
  case 0: // HOME
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_CYAN, ST77XX_BLACK);
    tft.println("--- SYSTEM ---");
    tft.setCursor(10, 80);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.println("Mission Time:");
    tft.setCursor(10, 120);
    tft.setTextSize(4);
    tft.setTextColor(ST77XX_GREEN, ST77XX_BLACK);
    tft.printf("%02d:%02d:%02d \n", (uptimeSec / 3600), ((uptimeSec % 3600) / 60), (uptimeSec % 60));
    break;

  case 1: // AMBIENTE
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
    tft.println("-- AMBIENTE --");
    tft.setCursor(10, 80);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.printf("Temp:  %5.1f C \n", temp);
    tft.setCursor(10, 120);
    tft.printf("Umid:  %5.1f %% \n", hum);
    tft.setCursor(10, 160);
    tft.printf("Press: %5.0f hPa \n", press);
    break;

  case 2: // UV
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_MAGENTA, ST77XX_BLACK);
    tft.println("--- RAD UV ---");
    tft.setCursor(10, 80);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.setTextSize(3);
    tft.printf("Idx: %4.1f \n", uvIndex);

    // Barra Grafica UV
    tft.fillRect(10, 140, 220, 20, ST77XX_BLACK);
    {
      int barW = map(uvIndex * 10, 0, 110, 0, 220); // Scala 0-11 UV
      if (barW > 220)
        barW = 220;
      if (barW < 0)
        barW = 0;
      uint16_t uvColor = ST77XX_GREEN;
      if (uvIndex > 3)
        uvColor = ST77XX_YELLOW;
      if (uvIndex > 6)
        uvColor = ST77XX_ORANGE;
      if (uvIndex > 8)
        uvColor = ST77XX_RED;
      tft.fillRect(10, 140, barW, 20, uvColor);
      tft.drawRect(10, 140, 220, 20, ST77XX_WHITE); // Bordo
    }
    tft.setCursor(10, 180);
    tft.setTextSize(1);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.println("0=Nullo | 3=Medio | 8+=Estremo  ");
    break;

  case 3: // CARDIO (BPM)
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_RED, ST77XX_BLACK);
    tft.println("--- CARDIO ---");
    tft.setCursor(10, 60);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);

    if (irValue < 50000)
    {
      tft.println("Dito non rilevato...");
      tft.setCursor(10, 100);
      tft.setTextSize(4);
      tft.println("BPM: --   ");
      tft.fillRect(10, 160, 220, 10, ST77XX_BLACK); // Cancella barra
    }
    else
    {
      if (bioLocked)
      {
        tft.setTextColor(ST77XX_GREEN, ST77XX_BLACK);
        tft.println("MISURA COMPLETATA!  ");
      }
      else
      {
        tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
        tft.println("Analisi in corso... ");
      }
      tft.setCursor(10, 100);
      tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
      tft.setTextSize(4);
      tft.printf("BPM: %3d \n", beatAvg);

      // Disegna barra di progresso
      tft.fillRect(10, 160, 220, 10, ST77XX_BLACK);
      tft.fillRect(10, 160, map(bioProgress, 0, 100, 0, 220), 10, ST77XX_RED);
      tft.drawRect(10, 160, 220, 10, ST77XX_WHITE);
    }
    break;

  case 4: // OSSIGENO (SpO2)
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_BLUE, ST77XX_BLACK);
    tft.println("--- O2 EMATICO ---");
    tft.setCursor(10, 60);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);

    if (irValue < 50000)
    {
      tft.println("Inserisci dito...   ");
      tft.setCursor(10, 100);
      tft.setTextSize(4);
      tft.println("-- %   ");
      tft.fillRect(10, 160, 220, 10, ST77XX_BLACK);
    }
    else
    {
      if (bioLocked)
      {
        tft.setTextColor(ST77XX_GREEN, ST77XX_BLACK);
        tft.println("MISURA COMPLETATA!  ");
      }
      else
      {
        tft.setTextColor(ST77XX_YELLOW, ST77XX_BLACK);
        tft.println("Analisi in corso... ");
      }
      tft.setCursor(10, 100);
      tft.setTextColor(ST77XX_CYAN, ST77XX_BLACK);
      tft.setTextSize(4);
      tft.printf("%3d %% \n", spo2);

      // Disegna barra di progresso
      tft.fillRect(10, 160, 220, 10, ST77XX_BLACK);
      tft.fillRect(10, 160, map(bioProgress, 0, 100, 0, 220), 10, ST77XX_BLUE);
      tft.drawRect(10, 160, 220, 10, ST77XX_WHITE);
    }
    break;

  case 5: // MICROFONO (DECIBEL)
    tft.setCursor(10, 10);
    tft.setTextColor(ST77XX_ORANGE, ST77XX_BLACK);
    tft.println("--- DECIBEL ---");
    tft.setCursor(10, 80);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.setTextSize(4);
    tft.printf("%5.1f dB \n", decibel);

    // Barra del volume stabilizzata
    tft.fillRect(10, 140, 220, 20, ST77XX_BLACK);
    int barWidth = map((long)decibel, 20, 100, 0, 220);
    if (barWidth > 220)
      barWidth = 220;
    if (barWidth < 0)
      barWidth = 0;
    tft.fillRect(10, 140, barWidth, 20, (decibel > 85 ? ST77XX_RED : ST77XX_GREEN));
    break;
  }
  delay(50); // ~20 FPS
}

// ==========================================
// CORE 1: SENSORI (Background Task)
// ==========================================
void setup1()
{
  delay(500);
  Wire.setSDA(PIN_SDA);
  Wire.setSCL(PIN_SCL);
  Wire.begin();
  Wire.setClock(400000);

  pinMode(PIN_UV, INPUT);
  bme.begin(0x76, &Wire);

  if (particleSensor.begin(Wire, I2C_SPEED_FAST))
  {
    particleSensor.setup();
    particleSensor.setPulseAmplitudeRed(0x1F);
    particleSensor.setPulseAmplitudeIR(0x1F);
  }

  i2s.setBCLK(I2S_SCK);
  i2s.setDATA(I2S_SD);
  i2s.setBitsPerSample(32);
  if (!i2s.begin(16000))
    Serial.println("Errore I2S!");
}

void loop1()
{
  // 1. Lettura Lenta (Ambiente)
  static unsigned long lastEnvRead = 0;
  if (millis() - lastEnvRead > 1000)
  {
    temp = bme.readTemperature();
    hum = bme.readHumidity();
    press = bme.readPressure() / 100.0F;

    // Converti UV Raw in Volts, poi in Indice UV
    int raw = analogRead(PIN_UV);
    float voltage = raw * (3.3 / 4095.0);
    uvIndex = voltage * 10.0; // Formula standard GUVA
    lastEnvRead = millis();
  }

  // 2. Lettura Cardio e SpO2 con "Target Lock"
  irValue = particleSensor.getIR();
  redValue = particleSensor.getRed();

  if (irValue < 50000)
  {
    // Se togli il dito: resetta tutto
    bioProgress = 0;
    beatsCounted = 0;
    bioLocked = false;
  }
  else if (!bioLocked)
  {
    // Se il dito c'è e non abbiamo ancora finito la misura
    if (checkForBeat(irValue) == true)
    {
      long delta = millis() - lastBeat;
      lastBeat = millis();
      float beatsPerMinute = 60 / (delta / 1000.0);

      if (beatsPerMinute < 200 && beatsPerMinute > 30)
      {
        beatAvg = (beatAvg == 0) ? beatsPerMinute : (beatAvg * 0.8) + (beatsPerMinute * 0.2);

        // Calcolo SpO2 migliorato (Più realistico)
        float ratio = (float)redValue / (float)irValue;
        int estimatedSpO2 = 104 - (1.7 * ratio); // Approssimazione MAX30102 standard
        if (estimatedSpO2 > 99)
          estimatedSpO2 = 99; // L'O2 non supera mai il 99-100%
        spo2 = (spo2 == 0) ? estimatedSpO2 : (spo2 * 0.8) + (estimatedSpO2 * 0.2);

        // Avanza il progresso: servono circa 8-10 battiti stabili per completare
        beatsCounted++;
        bioProgress = map(beatsCounted, 0, 10, 0, 100);

        if (bioProgress >= 100)
        {
          bioProgress = 100;
          bioLocked = true; // Blocca i valori a schermo!
        }
      }
    }
  }

  // 3. Lettura Microfono con Filtro Stabilizzatore
  if (i2s.available() > 0)
  {
    long sumSquares = 0;
    int validSamples = 0;
    for (int i = 0; i < 64; i++)
    {
      int32_t sample = i2s.read();
      if (sample != 0 && sample != -1)
      {
        sample = sample >> 12;
        sumSquares += (sample * sample);
        validSamples++;
      }
    }
    if (validSamples > 0)
    {
      float rms = sqrt((float)sumSquares / validSamples);
      if (rms > 0)
      {
        float currentDb = 20.0 * log10(rms) + OFFSET_DB;
        // Filtro molto più "pesante": 95% vecchio valore, 5% nuovo valore (Stabilizza i salti)
        decibel = (decibel * 0.95) + (currentDb * 0.05);
      }
    }
  }

  delay(5);
}
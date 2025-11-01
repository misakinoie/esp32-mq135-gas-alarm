#include <Arduino.h>

#define MQ_PIN     34          // AO do MQ-135 no GPIO34
#define PRINT_MS   1000        // imprime só 1x por segundo
#define CALIB_MS   15000       // 15s de auto-calibracao
#define SAMPLES    50          // amostras por segundo para média
#define BAR_WIDTH  50          // largura da barra ASCII

#define LED_PIN    26          // LED de alerta no GPIO26
#define BUZ_PIN    27          // Buzzer ativo 5V (ligado ao GND)
#define BTN_PIN    18          // Botão SONECA (para GND, com INPUT_PULLUP)

#define SNOOZE_MS  (5UL * 60UL * 1000UL)  // 5 minutos de soneca

// --- opções ---
const bool CSV_MODE = false;   // true = imprime "ts,adc,volts,ema,alarm,snooze"

// estado
unsigned long t0, lastPrint=0, lastBlink=0, lastBeep=0;
bool calibrated=false, alarm_on=false;
float ema=0, baseline=0, thr_on=0, thr_off=0;

// soneca
unsigned long snooze_until = 0;
unsigned long btn_last_change = 0;
bool          btn_last_level = true;  // pullup: true = solto
bool          btn_fired = false;

// ---- funções auxiliares ----
uint16_t readAvg() {
  uint32_t acc=0;
  for (int i=0;i<SAMPLES;i++){
    acc += analogRead(MQ_PIN);
    delay(1000 / SAMPLES); // total ~1s
  }
  return acc / SAMPLES; // 0..4095
}

void printBar(int value, int minV, int maxV){
  if (maxV <= minV) maxV = minV+1;
  int n = map(value, minV, maxV, 0, BAR_WIDTH);
  if (n < 0) n = 0; if (n > BAR_WIDTH) n = BAR_WIDTH;
  Serial.print('[');
  for (int i=0;i<BAR_WIDTH;i++) Serial.print(i < n ? '#' : ' ');
  Serial.print(']');
}

void ledOff(){ digitalWrite(LED_PIN, LOW); }
void ledOn() { digitalWrite(LED_PIN, HIGH); }

void ledBlink(unsigned long period_ms){
  if (millis() - lastBlink >= period_ms/2){
    lastBlink = millis();
    digitalWrite(LED_PIN, !digitalRead(LED_PIN));
  }
}

void buzzerOff(){ digitalWrite(BUZ_PIN, LOW); }
void buzzerOn() { digitalWrite(BUZ_PIN, HIGH); }

void buzzerBeep(unsigned long period_ms){
  if (millis() - lastBeep >= period_ms/2){
    lastBeep = millis();
    digitalWrite(BUZ_PIN, !digitalRead(BUZ_PIN));
  }
}

// botão com debounce e evento único por clique
void pollButton() {
  bool level = digitalRead(BTN_PIN);   // true = solto, false = pressionado
  unsigned long now = millis();

  if (level != btn_last_level) {
    btn_last_change = now;
    btn_last_level = level;
  }

  // se ficou pressionado estável por 40 ms
  if (!level && (now - btn_last_change) > 40) {
    if (!btn_fired) {
      btn_fired = true;
      // ativa soneca
      snooze_until = now + SNOOZE_MS;
      Serial.println(">> SONECA ativada por 5 minutos (buzzer silenciado).");
    }
  }

  // liberou o botão → permite novo clique
  if (level) {
    btn_fired = false;
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  analogReadResolution(12);       // 0..4095
  analogSetAttenuation(ADC_11db); // ~0..3.3V

  pinMode(LED_PIN, OUTPUT);
  pinMode(BUZ_PIN, OUTPUT);
  pinMode(BTN_PIN, INPUT_PULLUP);   // botão para GND
  ledOff();
  buzzerOff();

  t0 = millis();
  Serial.println("MQ-135 | Aguardando aquecimento e auto-calibracao (15s)...");
  Serial.println("Dica: deixe sem alcool/gas durante a calibracao.");
  Serial.println("Botao (GPIO18) = SONECA 5min (silencia o buzzer, mas LED continua).");
}

void loop() {
  pollButton();  // trata o botão sempre

  // leitura média “lenta” (mais legível)
  uint16_t adc = readAvg();
  if (ema == 0) ema = adc;                 // init EMA
  ema = 0.2f * adc + 0.8f * ema;           // suavizacao

  unsigned long now = millis();

  // LED durante a calibracao: pisca lento (800 ms)
  if (!calibrated) {
    ledBlink(800);
  }

  // fim da calibracao
  if (!calibrated && (now - t0) >= CALIB_MS) {
    calibrated = true;
    baseline  = ema;
    thr_on    = baseline * 1.6f;           // +60% aciona
    thr_off   = baseline * 1.4f;           // histerese
    ledOff(); // para de piscar; quem manda agora é o alarme
    buzzerOff();

    Serial.println("\n=== Calibracao concluida ===");
    Serial.print("Baseline(ADC): "); Serial.println(baseline,1);
    Serial.print("ON: "); Serial.print(thr_on,1);
    Serial.print(" | OFF: "); Serial.println(thr_off,1);
    Serial.println("============================\n");
  }

  // lógica do alarme + LED + buzzer
  if (calibrated) {
    if (!alarm_on && ema >= thr_on) {
      alarm_on = true;
      Serial.println("\n=== ⚠️  ALARME: NIVEL DE GAS ELEVADO! ⚠️ ===\n");
    }
    if (alarm_on && ema <= thr_off) {
      alarm_on = false;
      Serial.println("Alarme desativado (nivel normal).");
    }

    // LED: pisca rápido em alarme, apagado quando OK
    if (alarm_on) ledBlink(240);
    else          ledOff();

    // buzzer: só toca se NÃO estiver em soneca
    bool snoozed = (now < snooze_until);
    if (alarm_on && !snoozed) {
      buzzerBeep(400);   // 200ms on/200ms off
    } else {
      buzzerOff();
    }
  }

  // imprime só 1x por segundo
  if (now - lastPrint >= PRINT_MS) {
    lastPrint = now;
    float volts = (ema / 4095.0f) * 3.3f;
    bool snoozed = (now < snooze_until);

    if (CSV_MODE) {
      // timestamp,adc,volts,ema,alarm,snooze
      Serial.print(now); Serial.print(',');
      Serial.print(adc); Serial.print(',');
      Serial.print(volts,3); Serial.print(',');
      Serial.print(ema,1); Serial.print(',');
      Serial.print(alarm_on ? 1 : 0); Serial.print(',');
      Serial.println(snoozed ? 1 : 0);
    } else {
      Serial.print(calibrated ? (alarm_on ? "[ALERTA] " : "[OK]     ")
                              : "Calibrando... ");
      Serial.print("ADC:"); Serial.print((int)ema);
      Serial.print("  V:");  Serial.print(volts,3);

      if (calibrated) {
        Serial.print("  base:"); Serial.print(baseline,1);
        Serial.print("  on:");   Serial.print(thr_on,1);
        Serial.print("  off:");  Serial.print(thr_off,1);
        if (snoozed) Serial.print("  (SONECA)");
        Serial.print("\n  ");
        printBar((int)ema, (int)baseline, (int)thr_on);
      }
      Serial.println();
    }
  }
}

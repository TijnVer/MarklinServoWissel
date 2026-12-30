/*
  Modelbaan: 13 wisselservo's, 30 bezetmelders, 36 seinen en verbinding met de PC.
  Arduino Mega --I2C (20/21)--> PCA9685 0x40 (servo's) en 0x41-0x48 (seinen)
  Schakelaar: midden naar GND, zijkant naar de D-pin (41-53).

  Seriele lijn, 115200 baud, een regel per bericht:
   Mega -> PC:  H versie | B blok 0/1/2(onbekend) | W servo 0(recht)/1(afbuigend)/2(loopt)
                Z sein 0(rood)/1(geel)/2(groen) | V sein 0/1 (vastgezet op rood)
                N pin 0/1 (melder) | M pin procent (deel van de tijd stroom) | C blok pin | O bits (omgekeerd) | K (overzicht klaar)
   PC -> Mega:  ? | P blok pin | I servo 0/1 (13 = d48/d52 verwisseld) | R sein 0/1 | D (standaard)
*/
#include <Arduino.h>
#include <Wire.h>
#include <EEPROM.h>
#include <Adafruit_PWMServoDriver.h>

// >>> BAANTABELLEN (gemaakt door bron/gen.py, niet met de hand wijzigen)
const uint8_t AANTAL_BLOKKEN=30, AANTAL_SEINEN=36, AANTAL_LASSEN=33, EINDE=255;
// blokken aan weerszijden van elke las
const uint8_t LAS[][2] PROGMEM={{1,4},{2,5},{3,6},{1,15},{2,30},{3,12},{14,30},{15,16},{16,21},{16,17},{17,19},{17,22},{17,23},{19,24},{19,25},{19,26},{20,27},{20,28},{18,19},{18,20},{13,18},{13,14},{4,7},{6,8},{5,9},{7,10},{8,11},{9,29},{10,12},{13,29},{10,11},{11,29},{15,30}};
// blok, las a, las b, wissels die meetellen (bitmasker), stand daarvan (1=afbuigend)
struct Pad{uint8_t blok,a,b;uint16_t masker,stand;};
const Pad PADEN[] PROGMEM={
 {1,0,3,0x0000,0x0000},
 {2,1,4,0x0000,0x0000},
 {3,2,5,0x0000,0x0000},
 {4,0,22,0x0000,0x0000},
 {5,1,24,0x0000,0x0000},
 {6,2,23,0x0000,0x0000},
 {7,22,25,0x0000,0x0000},
 {8,23,26,0x0000,0x0000},
 {9,24,27,0x0000,0x0000},
 {10,30,28,0x0001,0x0000},
 {10,25,28,0x0001,0x0001},
 {11,26,30,0x0004,0x0000},
 {11,26,31,0x0004,0x0004},
 {29,27,29,0x0002,0x0000},
 {29,31,29,0x0002,0x0002},
 {12,28,5,0x0000,0x0000},
 {13,29,21,0x0008,0x0000},
 {13,29,20,0x0008,0x0008},
 {14,21,6,0x0000,0x0000},
 {15,3,7,0x0020,0x0000},
 {15,32,7,0x0020,0x0020},
 {30,4,32,0x0040,0x0000},
 {30,4,6,0x0040,0x0040},
 {16,7,9,0x0800,0x0000},
 {16,7,8,0x0800,0x0800},
 {17,9,12,0x0080,0x0000},
 {17,10,11,0x0080,0x0000},
 {17,9,11,0x0080,0x0080},
 {17,10,12,0x0080,0x0080},
 {18,20,18,0x0010,0x0000},
 {18,20,19,0x0010,0x0010},
 {19,18,13,0x1100,0x0000},
 {19,18,10,0x1100,0x0100},
 {19,18,15,0x1300,0x1000},
 {19,18,14,0x1300,0x1200},
 {20,19,16,0x0400,0x0000},
 {20,19,17,0x0400,0x0400},
 {21,8,255,0x0000,0x0000},
 {22,11,255,0x0000,0x0000},
 {23,12,255,0x0000,0x0000},
 {24,13,255,0x0000,0x0000},
 {25,14,255,0x0000,0x0000},
 {26,15,255,0x0000,0x0000},
 {27,16,255,0x0000,0x0000},
 {28,17,255,0x0000,0x0000}};
const uint8_t AANTAL_PADEN=45;
// blok waarin de trein voor het sein staat, las, 1=sein staat IN het blok (trein kwam binnen via las)
struct SeinDef{uint8_t blok,las,binnen;};
const SeinDef SEINEN[] PROGMEM={
 {4,0,0},
 {1,0,0},
 {5,1,0},
 {2,1,0},
 {6,2,0},
 {3,2,0},
 {4,22,0},
 {7,22,0},
 {6,23,0},
 {8,23,0},
 {5,24,0},
 {9,24,0},
 {7,25,0},
 {8,26,0},
 {9,27,0},
 {12,28,0},
 {13,29,0},
 {2,4,0},
 {3,5,0},
 {12,5,0},
 {1,3,0},
 {14,6,0},
 {16,7,0},
 {16,7,1},
 {13,29,1},
 {18,20,0},
 {18,20,1},
 {14,21,0},
 {21,8,0},
 {22,11,0},
 {23,12,0},
 {24,13,0},
 {25,14,0},
 {26,15,0},
 {27,16,0},
 {28,17,0}};
// <<< BAANTABELLEN

// ================================================================
// INSTELLINGEN: dit deel pas je zelf aan
// ================================================================
// Verhoog dit getal als je hieronder pinnen of wisselstanden wijzigt. Anders blijft
// gelden wat eerder vanaf de PC in de EEPROM is gezet.
const uint8_t CONFIG_VERSIE = 1;

// Pin van de bezetmelder per blok (zie MELDER_BEZET). -1 = nog niet bekend.
// 10 = d49, 11 = d51, 29 = d50, 15 = d44, 30 = d45.
// Bruikbaar: 22 t/m 40 en A1 t/m A13. Bloknummers staan in Plattegrond_ingevuld.drawio.
const int8_t STANDAARD_BLOKPIN[AANTAL_BLOKKEN] = {
  /* 1- 7*/ -1, -1, -1, -1, -1, -1, -1,
  /* 8-14*/ -1, -1, -1, -1, -1, -1, -1,
  /*15-21*/ -1, -1, -1, -1, -1, -1, -1,
  /*22-28*/ -1, -1, -1, -1, -1, -1, -1,
  /*29-30*/ -1, -1};

// Bit per servo: 1 = stand "recht" en "afbuigend" omgedraaid. Bit 13: d48 en d52 verwisseld.
const uint16_t STANDAARD_OMGEKEERD = 0;

const uint8_t MELDPINNEN[] = {22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
                              A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13};
const uint8_t AANTAL_MELDPINNEN = sizeof(MELDPINNEN);

// Okkie8 (Arcomora): trekt het blok stroom, dan trekt de okkie de pin naar 0V. Zonder stroom houdt
// de interne weerstand van de Arduino (INPUT_PULLUP) de pin op 5V. Zet dus geen weerstand naar GND.
const uint8_t MELDER_BEZET = LOW;

// Digitale rijstroom pulseert. Daarom telt de Arduino per meetvenster hoe vaak er stroom is.
// Bezet = minstens MELDER_DREMPEL procent van de metingen. Vrij = niet bezet, verder niets.
// Knippert een leeg blok: drempel hoger. Valt een bezet blok weg: drempel lager.
const uint8_t MELDER_DREMPEL = 20;    // procent, 1-100
const uint16_t MEETVENSTER_MS = 100;

const uint32_t STILSTAAND_MS = 60000; // staat een trein langer in een blok, dan krijgt een andere voorrang

const bool ZOEMER_AAN = true;
const uint8_t ZOEMER_PIN = A0;

// Seinen: 5 per PCA9685 (kanaal 0-14), eerste print op 0x41. Volgorde groen, geel, rood.
const uint8_t SEINPRINT_ADRES = 0x41;
const uint8_t SEINEN_PER_PRINT = 5;
const uint8_t AANTAL_SEINPRINTEN = (AANTAL_SEINEN + SEINEN_PER_PRINT - 1) / SEINEN_PER_PRINT;
const bool GEZAMENLIJKE_PLUS = true;          // false = gezamenlijke min
const uint16_t HELDERHEID[3] = {1600, 1600, 1600}; // groen, geel, rood: 0-4095
const uint8_t FADE_STAPPEN = 10;              // x 20 ms

// ================================================================
// PROGRAMMA
// ================================================================

// ---------------------------------------------------------------- wissels
const uint8_t AANTAL_SERVOS = 13;
struct Servo_ { uint8_t schakelaar; int minWaarde, maxWaarde; };
const Servo_ SERVOS[AANTAL_SERVOS] = {
  {49, 900, 2100}, {50, 900, 2100}, {51, 800, 2000}, {47, 800, 2100}, {53, 500, 2100},
  {44, 500, 2100}, {45, 500, 1900}, {41, 400, 1800}, {48, 600, 2000}, {43, 500, 2200},
  {46, 700, 1900}, {42, 700, 2100}, {52, 600, 2000}};
const uint8_t SERVO_STAP = 30, SERVO_INTERVAL = 30;
Adafruit_PWMServoDriver servoPrint(0x40);
int servoPositie[AANTAL_SERVOS];
uint32_t servoTijd[AANTAL_SERVOS];
uint8_t wisselStand[AANTAL_SERVOS];   // 0 recht, 1 afbuigend, 2 onderweg

// ---------------------------------------------------------------- instellingen in EEPROM
// 0-25: servoposities (zoals voorheen), vanaf 100: onderstaande
struct Config { uint16_t kenmerk; uint8_t versie; int8_t blokPin[AANTAL_BLOKKEN]; uint16_t omgekeerd; } config;
const int CONFIG_ADRES = 100;
const uint16_t KENMERK = 0xB4A6;
// Zoals het was met 28 blokken. Koppelingen daaruit blijven bij de eerste start behouden.
struct OudeConfig { uint16_t kenmerk; uint8_t versie; int8_t blokPin[28]; uint16_t omgekeerd; };
const uint16_t OUD_KENMERK = 0xB4A5;

void standaardConfig() {
  config.kenmerk = KENMERK;
  config.versie = CONFIG_VERSIE;
  memcpy(config.blokPin, STANDAARD_BLOKPIN, sizeof(config.blokPin));
  config.omgekeerd = STANDAARD_OMGEKEERD;
  EEPROM.put(CONFIG_ADRES, config);
}

// ---------------------------------------------------------------- melders en seinen
uint8_t meldStand[AANTAL_MELDPINNEN];    // 1 = bezet
uint16_t meldTeller[AANTAL_MELDPINNEN];  // metingen met stroom in dit venster
uint8_t meldProcent[AANTAL_MELDPINNEN], procentVerstuurd[AANTAL_MELDPINNEN];
uint8_t blokStand[AANTAL_BLOKKEN + 1];   // 0 vrij, 1 bezet, 2 onbekend
uint32_t blokSinds[AANTAL_BLOKKEN + 1];

Adafruit_PWMServoDriver *seinPrint[AANTAL_SEINPRINTEN];
uint8_t seinBeeld[AANTAL_SEINEN];        // 0 rood, 1 geel, 2 groen
bool seinVast[AANTAL_SEINEN], seinRecht[AANTAL_SEINEN];
uint8_t ledNiveau[AANTAL_SEINEN][3];     // 0..FADE_STAPPEN

void meld(char soort, int a, int b) {
  Serial.print(soort); Serial.print(' '); Serial.print(a); Serial.print(' '); Serial.println(b);
}

void stuurOverzicht() {
  Serial.print(F("H ")); Serial.println(CONFIG_VERSIE);
  for (uint8_t i = 0; i < AANTAL_BLOKKEN; i++) meld('C', i + 1, config.blokPin[i]);
  Serial.print(F("O ")); Serial.println(config.omgekeerd);
  for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++) { meld('N', MELDPINNEN[i], meldStand[i]); meld('M', MELDPINNEN[i], meldProcent[i]); }
  for (uint8_t i = 0; i < AANTAL_SERVOS; i++) meld('W', i, wisselStand[i]);
  for (uint8_t i = 1; i <= AANTAL_BLOKKEN; i++) meld('B', i, blokStand[i]);
  for (uint8_t i = 0; i < AANTAL_SEINEN; i++) { meld('Z', i + 1, seinBeeld[i]); meld('V', i + 1, seinVast[i]); }
  Serial.println('K');
}

void werkWisselsBij() {
  uint32_t nu = millis();
  for (uint8_t i = 0; i < AANTAL_SERVOS; i++) {
    bool laag = digitalRead(SERVOS[i].schakelaar) == LOW;
    int doel = laag ? SERVOS[i].maxWaarde : SERVOS[i].minWaarde;
    if (servoPositie[i] != doel && nu - servoTijd[i] >= SERVO_INTERVAL) {
      servoTijd[i] = nu;
      if (servoPositie[i] < doel) servoPositie[i] = min(servoPositie[i] + SERVO_STAP, doel);
      else servoPositie[i] = max(servoPositie[i] - SERVO_STAP, doel);
      servoPrint.writeMicroseconds(i, servoPositie[i]);
      if (servoPositie[i] == doel) EEPROM.put(i * sizeof(int), servoPositie[i]);
    }
    uint8_t stand = servoPositie[i] != doel ? 2 : (laag ^ ((config.omgekeerd >> i) & 1));
    if (stand != wisselStand[i]) { wisselStand[i] = stand; meld('W', i, stand); }
  }
}

void werkBlokkenBij() {
  for (uint8_t b = 1; b <= AANTAL_BLOKKEN; b++) {
    uint8_t s = 2;
    for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++)
      if (MELDPINNEN[i] == config.blokPin[b - 1]) s = meldStand[i];
    if (s == blokStand[b]) continue;
    blokStand[b] = s;
    blokSinds[b] = millis();
    meld('B', b, s);
  }
}

void leesMelders() {
  static uint32_t begin = 0;
  static uint16_t metingen = 0;
  static uint8_t venster = 0;
  for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++)
    if (digitalRead(MELDPINNEN[i]) == MELDER_BEZET) meldTeller[i]++;
  metingen++;
  if (millis() - begin < MEETVENSTER_MS) return;
  begin = millis();
  bool verstuur = ++venster >= 10;             // percentages hooguit een keer per seconde
  if (verstuur) venster = 0;
  for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++) {
    meldProcent[i] = (uint32_t)meldTeller[i] * 100 / metingen;
    meldTeller[i] = 0;
    if (verstuur && meldProcent[i] != procentVerstuurd[i]) {
      procentVerstuurd[i] = meldProcent[i];
      meld('M', MELDPINNEN[i], meldProcent[i]);
    }
    uint8_t bezet = meldProcent[i] >= MELDER_DREMPEL;
    if (bezet == meldStand[i]) continue;
    meldStand[i] = bezet;
    meld('N', MELDPINNEN[i], bezet);
    if (ZOEMER_AAN) tone(ZOEMER_PIN, 2000, 120);
  }
  metingen = 0;
  werkBlokkenBij();
}

// ---------------------------------------------------------------- seinlogica
const uint8_t GEEN = 254;

uint16_t padStand, padLoopt;   // wisselstanden als bitmasker, met d48/d52 zo nodig verwisseld

void bepaalPadStand() {
  padStand = padLoopt = 0;
  for (uint8_t i = 0; i < AANTAL_SERVOS; i++) {
    uint8_t bron = i;
    if ((config.omgekeerd >> 13) & 1) { if (i == 8) bron = 12; else if (i == 12) bron = 8; }
    if (wisselStand[bron] == 1) padStand |= 1 << i;
    if (wisselStand[bron] == 2) padLoopt |= 1 << i;
  }
}

// Waar komt een trein uit die blok b via las 'in' binnenrijdt, bij de huidige wisselstand?
uint8_t volgPad(uint8_t b, uint8_t in) {
  for (uint8_t i = 0; i < AANTAL_PADEN; i++) {
    if (pgm_read_byte(&PADEN[i].blok) != b) continue;
    Pad p;
    memcpy_P(&p, &PADEN[i], sizeof(p));
    if (p.a != in && p.b != in) continue;
    if ((p.masker & padLoopt) || (padStand & p.masker) != p.stand) continue;
    return p.a == in ? p.b : p.a;
  }
  return GEEN;
}

uint8_t anderBlok(uint8_t las, uint8_t b) {
  uint8_t x = pgm_read_byte(&LAS[las][0]);
  return x == b ? pgm_read_byte(&LAS[las][1]) : x;
}

uint8_t zoekSein(uint8_t blok, uint8_t las, uint8_t binnen) {
  for (uint8_t i = 0; i < AANTAL_SEINEN; i++)
    if (pgm_read_byte(&SEINEN[i].blok) == blok && pgm_read_byte(&SEINEN[i].las) == las &&
        pgm_read_byte(&SEINEN[i].binnen) == binnen) return i;
  return GEEN;
}

// Loopt de weg af tot het volgende sein. Geeft de blokken terug als bitmasker, 0 = moet rood zijn.
uint32_t zoekRijweg(uint8_t s, uint8_t &volgend) {
  uint8_t b = pgm_read_byte(&SEINEN[s].blok), las = pgm_read_byte(&SEINEN[s].las);
  uint32_t masker = 0;
  volgend = GEEN;
  if (pgm_read_byte(&SEINEN[s].binnen)) las = volgPad(b, las);
  if (las == GEEN) return 0;
  for (uint8_t stap = 0; stap < 8; stap++) {
    b = anderBlok(las, b);
    if (blokStand[b] != 0) return 0;           // bezet of onbekend
    masker |= 1UL << (b - 1);
    volgend = zoekSein(b, las, 1);
    if (volgend != GEEN) return masker;
    las = volgPad(b, las);
    if (las == GEEN) return 0;                 // wissel ligt verkeerd of loopt
    if (las == EINDE) return masker;           // kopspoor
    volgend = zoekSein(b, las, 0);
    if (volgend != GEEN) return masker;
  }
  return 0;
}

// Rang voor het toewijzen van een rijweg: rijdende trein voor stilstaande, voor lege aanloop.
uint8_t rang(uint8_t s) {
  uint8_t b = pgm_read_byte(&SEINEN[s].blok);
  if (blokStand[b] != 1) return 0;
  uint8_t r = millis() - blokSinds[b] < STILSTAAND_MS ? 4 : 2;
  return r + (seinRecht[s] ? 1 : 0);           // wie de rijweg al heeft, houdt hem
}

void berekenSeinen() {
  static uint32_t rijweg[AANTAL_SEINEN];
  uint8_t volgend[AANTAL_SEINEN], r[AANTAL_SEINEN];
  bool open[AANTAL_SEINEN], klaar[AANTAL_SEINEN];
  uint32_t vergeven = 0;
  bepaalPadStand();
  for (uint8_t i = 0; i < AANTAL_SEINEN; i++) {
    rijweg[i] = zoekRijweg(i, volgend[i]);
    if (seinVast[i]) rijweg[i] = 0;
    r[i] = rang(i);
    open[i] = klaar[i] = false;
  }
  for (uint8_t n = 0; n < AANTAL_SEINEN; n++) {
    uint8_t best = GEEN;
    for (uint8_t i = 0; i < AANTAL_SEINEN; i++) {
      if (klaar[i]) continue;
      if (best == GEEN || r[i] > r[best]) { best = i; continue; }
      if (r[i] == r[best] && r[i] && (int32_t)(blokSinds[pgm_read_byte(&SEINEN[i].blok)] -
                                              blokSinds[pgm_read_byte(&SEINEN[best].blok)]) < 0) best = i;
    }
    klaar[best] = true;
    open[best] = rijweg[best] && !(rijweg[best] & vergeven);
    if (open[best] && r[best]) vergeven |= rijweg[best];
    seinRecht[best] = open[best] && r[best];
  }
  for (uint8_t i = 0; i < AANTAL_SEINEN; i++) {
    uint8_t beeld = !open[i] ? 0 : (volgend[i] != GEEN && open[volgend[i]]) ? 2 : 1;
    if (beeld != seinBeeld[i]) { seinBeeld[i] = beeld; meld('Z', i + 1, beeld); }
  }
}

void schrijfLed(uint8_t s, uint8_t kleur) {
  uint16_t w = (uint32_t)HELDERHEID[kleur] * ledNiveau[s][kleur] / FADE_STAPPEN;
  seinPrint[s / SEINEN_PER_PRINT]->setPin(s % SEINEN_PER_PRINT * 3 + kleur, w, GEZAMENLIJKE_PLUS);
}

void dimSeinen() {
  for (uint8_t s = 0; s < AANTAL_SEINEN; s++)
    for (uint8_t k = 0; k < 3; k++) {
      uint8_t doel = k == 2 - seinBeeld[s] ? FADE_STAPPEN : 0;
      if (ledNiveau[s][k] == doel) continue;
      ledNiveau[s][k] += ledNiveau[s][k] < doel ? 1 : -1;
      schrijfLed(s, k);
    }
}

// ---------------------------------------------------------------- opdrachten van de PC
void voerUit(char *regel) {
  int a = -1, b = -1;
  char *p = strchr(regel, ' ');
  if (p) { a = atoi(p + 1); p = strchr(p + 1, ' '); if (p) b = atoi(p + 1); }
  switch (regel[0]) {
    case '?': stuurOverzicht(); return;
    case 'P': {
      if (a < 1 || a > AANTAL_BLOKKEN) return;
      bool goed = b == -1;
      for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++) if (MELDPINNEN[i] == b) goed = true;
      if (!goed) return;
      for (uint8_t i = 0; i < AANTAL_BLOKKEN; i++)      // een pin hoort bij een blok
        if (b != -1 && config.blokPin[i] == b && i != a - 1) { config.blokPin[i] = -1; meld('C', i + 1, -1); }
      config.blokPin[a - 1] = b;
      meld('C', a, b);
      break;
    }
    case 'I':
      if (a < 0 || a > 13 || b < 0 || b > 1) return;
      bitWrite(config.omgekeerd, a, b);
      Serial.print(F("O ")); Serial.println(config.omgekeerd);
      break;
    case 'R':
      if (a < 1 || a > AANTAL_SEINEN) return;
      seinVast[a - 1] = b == 1;
      meld('V', a, b == 1);
      return;
    case 'D': standaardConfig(); stuurOverzicht(); return;
    default: return;
  }
  EEPROM.put(CONFIG_ADRES, config);
}

void leesPC() {
  static char regel[24];
  static uint8_t n = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') { regel[n] = 0; if (n) voerUit(regel); n = 0; }
    else if (n < sizeof(regel) - 1) regel[n++] = c;
  }
}

// ----------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  Wire.begin();

  EEPROM.get(CONFIG_ADRES, config);
  if (config.kenmerk != KENMERK || config.versie != CONFIG_VERSIE) {
    OudeConfig oud;
    EEPROM.get(CONFIG_ADRES, oud);
    standaardConfig();
    if (oud.kenmerk == OUD_KENMERK && oud.versie == CONFIG_VERSIE) {
      memcpy(config.blokPin, oud.blokPin, sizeof(oud.blokPin));   // 29 en 30 zijn nieuw en blijven los
      config.omgekeerd = oud.omgekeerd;
      EEPROM.put(CONFIG_ADRES, config);
    }
  }

  servoPrint.begin();
  servoPrint.setPWMFreq(50);
  for (uint8_t i = 0; i < AANTAL_SERVOS; i++) {
    pinMode(SERVOS[i].schakelaar, INPUT_PULLUP);
    int pos;
    EEPROM.get(i * sizeof(int), pos);
    servoPositie[i] = pos >= SERVOS[i].minWaarde && pos <= SERVOS[i].maxWaarde ? pos : SERVOS[i].minWaarde;
    servoPrint.writeMicroseconds(i, servoPositie[i]);
    wisselStand[i] = 2;
  }

  for (uint8_t i = 0; i < AANTAL_SEINPRINTEN; i++) {
    seinPrint[i] = new Adafruit_PWMServoDriver(SEINPRINT_ADRES + i);
    seinPrint[i]->begin();
    seinPrint[i]->setPWMFreq(200);
    seinPrint[i]->setOutputMode(!GEZAMENLIJKE_PLUS);  // gezamenlijke plus: open drain
  }
  Wire.setClock(400000);
  Wire.setWireTimeout(3000, true);                    // losse I2C-draad mag de baan niet laten hangen
  for (uint8_t s = 0; s < AANTAL_SEINEN; s++)
    for (uint8_t k = 0; k < 3; k++) schrijfLed(s, k);

  for (uint8_t i = 0; i < AANTAL_MELDPINNEN; i++) pinMode(MELDPINNEN[i], INPUT_PULLUP);
  delay(5);
  for (uint8_t b = 1; b <= AANTAL_BLOKKEN; b++) blokStand[b] = 2;
  for (uint16_t t = 0; t <= MEETVENSTER_MS; t++) { leesMelders(); delay(1); }   // eerste meting
  werkWisselsBij();
  werkBlokkenBij();
  berekenSeinen();
  stuurOverzicht();
}

void loop() {
  static uint32_t vorigeSein = 0, vorigeDim = 0;
  leesPC();
  werkWisselsBij();
  leesMelders();
  uint32_t nu = millis();
  if (nu - vorigeSein >= 50) { vorigeSein = nu; berekenSeinen(); }
  if (nu - vorigeDim >= 20) { vorigeDim = nu; dimSeinen(); }
}

//#define ROLE_BMS
#define ROLE_AFF

// pin
const uint8_t PIN_TX = 4;
const uint8_t PIN_RX = 5;
const uint8_t PIN_VOLT = A0;
const uint8_t PIN_TEMP = A1;
const uint8_t PIN_AMP = A2;
const uint8_t PIN_MUTE = 2; 
const uint8_t PIN_CORRUPT = 3; // bouton trames fausses
const uint8_t LED_OK = 8; 
const uint8_t LED_ERR = 9;
const uint16_t BIT_US = 1000;

enum Erreur { ERR_CHECKSUM = 1, ERR_TIMEOUT, ERR_DEFAUT, ERR_BUS };

class Exception {
  public :
  Erreur code; //type
  int info;//numero du defaut)
};

Exception g_ex;
bool exceEnAttente = false;
//memorise lexception puis quitte la fonction en cours 
#define THROW(c, i)  do { g_ex.code = (c); g_ex.info = (i); exceEnAttente = true; return; } while (0)

#define PROPAGER if (exceEnAttente) return
#define TRY exceEnAttente = false;
#define CATCH(e) if (exceEnAttente) { exceEnAttente = false; const Exception& e = g_ex;
#define END_TRY      }

class Bus {
  bool envoyerBit(bool niveau) {
    if (niveau == true) {
      digitalWrite(PIN_TX, HIGH);
    }
    else {
      digitalWrite(PIN_TX, LOW);
    }
    delayMicroseconds(BIT_US / 2);
    bool testteebt = (digitalRead(PIN_RX) == HIGH); // surveillance de bit
    delayMicroseconds(BIT_US / 2);
    return testteebt == niveau;
  }

public:
  void begin() {
    pinMode(PIN_TX, OUTPUT);
    digitalWrite(PIN_TX, HIGH);  // au repos dioda ne conduit pas
    pinMode(PIN_RX, INPUT_PULLUP);
  }

  bool envoyerOctet(uint8_t o) {                   // faux = erreur de bit
    if (!envoyerBit(false)) return false; //SOF
    for (uint8_t i = 0; i < 8; i++)
      if (!envoyerBit((o >> i) & 1)) return false; // 8 bits poids faible d'abord
    return envoyerBit(true); //EOF
  }

  void liberer() {  // apres une erreur : on lache la ligne
    digitalWrite(PIN_TX, HIGH);
    delayMicroseconds(BIT_US * 12);
  }

  bool lireOctet(uint8_t& o, uint8_t attenteBits) {// kenha faux rien recu ou bit d'arret absent
    bool depart = false;    // on attend le bit de depart (ligne a 0)
    for (uint16_t i = 0; i < attenteBits * 10 && !depart; i++) {
      if (digitalRead(PIN_RX) == LOW) depart = true;
      else delayMicroseconds(BIT_US / 10);
    }
    if (!depart) return false;

    delayMicroseconds(BIT_US + BIT_US /2);
    uint8_t v = 0;
    for (uint8_t i = 0; i < 8; i++) {
      if (digitalRead(PIN_RX) == HIGH) v |= (1 << i);
      delayMicroseconds(BIT_US);
    }
    o = v;
    return digitalRead(PIN_RX) == HIGH;
  }

  void attendreRepos() { // se resynchroniser : 10 bits a 1 de suite
    uint8_t hauts = 0;
    for (uint16_t i = 0; i < 300 && hauts < 10; i++) {
      if (digitalRead(PIN_RX) == HIGH) hauts++; else hauts = 0;
      delayMicroseconds(BIT_US);
    }
  }
};

Bus bus;

class Trame {
  public :
  int tension; //720 = 72.0 V
  int temp;
  int courant;    
  int defaut;
};

class Noeud {
public:
  virtual void run() = 0;  // travail du noeud (peut lancer une exception)

  virtual void traiter(const Exception& e) {       // traitement par defaut d'une exception
    Serial.print("erreur "); Serial.println((int)e.code);
  }
  
  void boucle() {
    TRY
      run();
    CATCH(e)
      traiter(e);
    END_TRY
  }
};

class Bms : public Noeud {
  uint32_t dernierEnvoi = 0, dernierAff = 0, dernierMsgBus = 0;
public:
  bool muet= false;  
  bool corrompu =false;

  void mesurer(Trame& t) {
    t.tension = 600 + (long)analogRead(PIN_VOLT) * 240 / 1023;    // 60.0 a 84.0 V
    t.temp= -10 + (long)analogRead(PIN_TEMP) * 90 / 1023;     // -10 a 80 C
    t.courant = (long)analogRead(PIN_AMP) * 100 / 1023 - 50;      // -50 a +50 A

    if (t.temp > 60)  t.defaut = 1;   
    else if (t.tension > 830) t.defaut = 2;   
    else if (t.tension < 620) t.defaut = 3;
    else  t.defaut = 0;
  }

  void envoyer(const Trame& t) {
    uint8_t o[7];
    o[0] = 0xA5;
    o[1] =t.tension >> 8;
    o[2] = t.tension & 0xFF;
    o[3] = t.temp + 40;
    o[4] = t.courant + 50;
    o[5] = t.defaut;
    o[6] = o[1] ^ o[2] ^ o[3] ^ o[4] ^ o[5]; 
    if (corrompu) o[6] ^= 0x01; // on inverse

    for (uint8_t i = 0; i < 7; i++) {
      if (!bus.envoyerOctet(o[i])) { // surveillance de bit : erreur !
        bus.liberer(); //relache la ligne (TX = HIGH)
        THROW(ERR_BUS, i); //leve lexception avec le numéro de l'octet fautif (i)
      }
    }
  }

  void run() {
    if (muet || millis() - dernierEnvoi < 100) return;
    dernierEnvoi = millis();

    Trame t;
    mesurer(t);

    if (millis() - dernierAff >= 1000) { // affichage par seconde
      dernierAff = millis();
      Serial.print("BMS     U="); Serial.print(t.tension / 10); Serial.print('.'); Serial.print(t.tension % 10);
      Serial.print(" V  T="); Serial.print(t.temp);
      Serial.print(" C  I="); Serial.print(t.courant);
      Serial.print(" A  defaut="); Serial.println(t.defaut);
    }

    envoyer(t);
    PROPAGER; 
  }
};

class Afficheur : public Noeud {
  uint8_t  compteur = 0;
  uint32_t derniereTrame = 0, octets = 0, dernierDiag = 0;
  bool recu = false, perdu = false;
  Trame t;

  const char* nomDefaut(int d) {
    if (d == 1) return "surchauffe";
    if (d == 2) return "tension trop haute";
    if (d == 3) return "tension trop basse";
    return "inconnu";
  }

  void decoder(const uint8_t* b) {
    int ancien = t.defaut;
    t.tension = (b[1] << 8) | b[2];
    t.temp    = b[3] - 40;
    t.courant = b[4] - 50;
    t.defaut  = b[5];
    recu = true; perdu = false; derniereTrame = millis();

    if (++compteur >= 10) {  // un affichage par seconde
      compteur = 0;
      Serial.print("Display U="); Serial.print(t.tension / 10); Serial.print('.'); Serial.print(t.tension % 10);
      Serial.print(" V  T="); Serial.print(t.temp);
      Serial.print(" C  I="); Serial.print(t.courant); Serial.println(" A");
    }
    if (t.defaut != ancien) {   // le defaut vient d'apparaitre ou de disparaitre
      if (t.defaut != 0) THROW(ERR_DEFAUT, t.defaut);
      Serial.println("Display defaut efface");
    }
  }

public:
  Afficheur() { t.tension = 0; t.temp = 0; t.courant = 0; t.defaut = 0; }

  void run() {
    if (recu && !perdu) {
      digitalWrite(LED_OK, HIGH);
    }
    else {
      digitalWrite(LED_OK, LOW);
    }
    
    if (t.defaut != 0 || perdu) {
      digitalWrite(LED_ERR, HIGH);
    }
    else {
      digitalWrite(LED_ERR, LOW);
    }
    if (!recu && millis() - dernierDiag >= 2000) {
      dernierDiag = millis();
      Serial.print("Display waiting ... octets recus = "); Serial.print(octets);
      Serial.print("  ligne D5 = "); Serial.println(digitalRead(PIN_RX));
    }

    if (recu && !perdu && millis() - derniereTrame > 500) {   // 5 trames manquantes
      perdu = true;
      THROW(ERR_TIMEOUT, 0);
    }

    if (digitalRead(PIN_RX) == HIGH) return;       // ligne au repos

    uint8_t buf[7];
    for (uint8_t i = 0; i < 7; i++) { // un bit de depart arrive : on lit la trame
    uint8_t attente;
    if (i == 0) {
      attente = 1;
    }
    else {
      attente = 5;
    }

if (!bus.lireOctet(buf[i], attente)) {
  bus.attendreRepos();
  THROW(ERR_CHECKSUM, 0);
} octets++;
    }
    if (buf[0] != 0xA5 || buf[6] != (buf[1] ^ buf[2] ^ buf[3] ^ buf[4] ^ buf[5])) {
      bus.attendreRepos();
      THROW(ERR_CHECKSUM, 0);
    }
    decoder(buf);      // peut lancer ERR_DEFAUT
  }

  void traiter(const Exception& e) {  
    if (e.code == ERR_CHECKSUM)     Serial.println("Display: trame corrompue | ignore it");
    else if (e.code == ERR_TIMEOUT) Serial.println("Display TIMEOUT : plus de trame du BMS");
    else if (e.code == ERR_DEFAUT) { Serial.print("Display DEFAUT BATTERIE : "); Serial.println(nomDefaut(e.info)); }
    else Noeud::traiter(e);
  }
};

#ifdef ROLE_BMS
Bms noeud;
#else
Afficheur noeud;
#endif

void setup() {
  Serial.begin(115200);
  pinMode(PIN_MUTE, INPUT_PULLUP);
  pinMode(PIN_CORRUPT, INPUT_PULLUP);
  pinMode(LED_OK, OUTPUT);
  pinMode(LED_ERR, OUTPUT);
  bus.begin();

  digitalWrite(LED_OK, HIGH); //test test
  digitalWrite(LED_ERR, HIGH);
  delay(500);
  digitalWrite(LED_OK, LOW);
  digitalWrite(LED_ERR, LOW);
}

void loop() {
#ifdef ROLE_BMS
  noeud.muet = (digitalRead(PIN_MUTE) == LOW);
  noeud.corrompu =(digitalRead(PIN_CORRUPT) == LOW);
#endif
  noeud.boucle();
}

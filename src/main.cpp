#include <Arduino.h>
#include <esp_now.h>
#include <WiFi.h>
#include <PubSubClient.h>

#if CONFIG_FREERTOS_UNICORE
#define ARDUINO_RUNNING_CORE 0
#else
#define ARDUINO_RUNNING_CORE 1
#endif

// síť
const char* ssid = "SSID";
const char* heslo = "heslo";

const char* mqtt_user = "user";
const char* mqtt_heslo = "heslo";
const char* mqtt_klient_id = "id";
String prijataZprava = "";
IPAddress server(192,168,68,57);

// MQTT témata pro jednotlivé ESP
const char* mqttTopicEsp[] = {
  "Sklenik1/ESP1",
  "Sklenik1/ESP2",
  "Sklenik1/ESP3",
  "Sklenik2/ESP4",
  "ESP5"
};

// struktura pro data
struct struct_message {
  int id;
  float teplota;
  float vlhkost_pudy;
  float vlhkost_pudy2;
  float vlhkost_vzduchu;
  int napeti_baterie;
};

// struktura pro data s MAC adresou zprávy
struct struct_message_s_mac {
  uint8_t mac_addr[6];
  struct_message data;
};

// struktura pro frontu
const int delka_fronty = 10;
const int velikost_fronty = sizeof(struct_message_s_mac);
static QueueHandle_t espNowQueue;


// MQTT callback, nevyužívá se
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  prijataZprava = "";
  Serial.println("Přijato zpráva na téma: " + String(topic));
}

WiFiClient wifiClient;
PubSubClient mqttClient(server, 1883, mqttCallback, wifiClient);

void mqttPripojeni() {
    if(mqttClient.connect(mqtt_klient_id, mqtt_user, mqtt_heslo)) 
    {
      mqttClient.publish("testTopic", "odeslana zprava"); // odešle MQTT zprávu, test že se ESP připojilo
    }
    else 
    {
      Serial.print("Nepodařilo se připojit, chyba: ");
      Serial.println(mqttClient.state());
    }
}

// funkce pro získání MQTT tématu podle id_esp, vrací téma jako String
String getMqttTopicEsp(uint8_t id_esp) {
  if (id_esp < 5) { // kontrola, zda je id_esp v správném rozsahu
    return mqttTopicEsp[id_esp]; // vrací MQTT téma dle id_esp, které přijde v ESP-NOW
  } else {
    return "MimoRozsah"; // pokud je id_esp mimo rozsah
  }
}

// funkce pro odeslání MQTT zprávy z fronty
void mqttZprava (const struct_message_s_mac& zprava_Z_Queue) {
  struct_message prichoziData; // vytvoření struktury pro příchozí zprávu z fronty
  prichoziData = zprava_Z_Queue.data; // získání dat z fronty bez MAC
  // vytvoření zprávy ve formátu JSON, příchozí data upraví do požadované struktury pro odeslání na MQTT server
  String zprava = "{\"teplota\":" + String(prichoziData.teplota) 
    + ",\"vlhkost_pudy\":" + String(prichoziData.vlhkost_pudy) 
    + ",\"vlhkost_pudy2\":" + String(prichoziData.vlhkost_pudy2) 
    + ",\"vlhkost_vzduchu\":" + String(prichoziData.vlhkost_vzduchu) 
    + ",\"napeti_baterie\":" + String(prichoziData.napeti_baterie) + "}";
  String mqttTopic = getMqttTopicEsp(prichoziData.id); // získání MQTT tématu podle id_esp pomocí funkce
  mqttClient.publish(mqttTopic.c_str(), zprava.c_str()); // odeslání na téma + zpráva
}

// zpracování příchozí zprávy z ESP-NOW, nastaveno jako callback
void EspNowPrichoziData(const uint8_t *mac_addr, const uint8_t *prichoziDataByte, int len) {
  struct_message_s_mac novaZpravaDoQueue; //
  memcpy(novaZpravaDoQueue.mac_addr, mac_addr, 6); // kopírování MAC do struktury pro frontu, nutné použít memcpy (mac_adrr je uint8_t a nelze tedy přiřadit přímo)

  // kontrola velikosti příchozích dat, aby nedošlo k přetečení
  int velikostDatByte = len;
  if (velikostDatByte > sizeof(novaZpravaDoQueue.data)) {
    velikostDatByte = sizeof(novaZpravaDoQueue.data);
  }
  memset(&novaZpravaDoQueue.data, 0, sizeof(novaZpravaDoQueue.data)); // vymaže data před kopírováním (aby nezůstaly data z přechozí zprávy)
  memcpy(&novaZpravaDoQueue.data, prichoziDataByte, velikostDatByte); // kopíruje data pro strukturu do fronty

  BaseType_t xHigherPriorityTaskWoken = pdFALSE; // proměnná pro kontrolu, jestli je potřeba přepnout na jiný úkol po přidání do fronty
  xQueueSendFromISR(espNowQueue, &novaZpravaDoQueue, &xHigherPriorityTaskWoken); // přidá příchozí data zprávy do fronty

  if (xHigherPriorityTaskWoken == pdTRUE) 
  {
    portYIELD_FROM_ISR(); // uvolní procesor pro jiný úkol
  }
}

void setupWifi() {
  delay(10);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false); // zakázání režimu spánku Wi-FI
  WiFi.begin(ssid, heslo);
  while (WiFi.status() != WL_CONNECTED) { // čeká než se připojí k Wi-Fi
    delay(500);
  }
}

void setupEspNow() {
  if (esp_now_init() != ESP_OK) { // inicializace ESP-NOW, pokud se nepovede, tak se ESP restartuje
    ESP.restart();
    return;
  }
  esp_now_register_recv_cb(EspNowPrichoziData); // nastaví callback pro příjem dat z ESP-NOW (esp_now_info, data, délka dat)
}

void setupMqtt() {
  mqttClient.setServer(server, 1883); // informace pro připojení k MQTT serveru (IP + port)
  mqttClient.setCallback(mqttCallback); // nastavení callbacku pro příjem MQTT zpráv
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  
  espNowQueue = xQueueCreate(delka_fronty, velikost_fronty); // inicialozace fronty max 10 položek, velikost položky sizeof(struct_message_s_mac)
  if (espNowQueue == NULL) { // pokud se fronta nevytvoří, tak se esp restartuje
    delay(10000);
    ESP.restart();
    return;
  }

  setupWifi(); // připojení k WiFI
  setupEspNow(); // inicializace ESP NOW pro příjem zpráv
  setupMqtt(); // připojení k MQTT serveru
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) { // pokud není připojeny k Wi-Fi, tak se pokusí znovu připojit
    setupWifi();
  }

  if(!mqttClient.connected()) { // pokud není klient připojen k MQTT serveru, tak se pokusí znovu připojit
    static unsigned long posledniPokusPripojeni = 0;
    if (millis() - posledniPokusPripojeni > 3000) { // pokus o připojení každých 5 sekund
      posledniPokusPripojeni = millis();
      mqttPripojeni();
    }
  }
  
  if(mqttClient.connected()) {
    mqttClient.loop(); // musí se volat v každé iteraci, aby se udrželo spojení s MQTT serverem
  }
  
  struct_message_s_mac zpravaNaOdeslani_Z_Queue;
  //ziskaní dat z fronty
  if (xQueueReceive(espNowQueue, &zpravaNaOdeslani_Z_Queue, (TickType_t)0) == pdPASS) { // pokud přijde data data do f
      if (mqttClient.connected()){
        mqttZprava(zpravaNaOdeslani_Z_Queue); // odeslání MQTT zprávy z fronty
      }
      else {
        Serial.println("MQTT není připojeno, zpráva nebude odeslána");
      }
  }

  delay(1); // uvolnění procesru pro jiné úkoly
  }





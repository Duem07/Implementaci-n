#include <WiFi.h>              // Librería para conexión WiFi en ESP32
#include <PubSubClient.h>     // Librería para comunicación MQTT
#include <HTTPClient.h>       // Librería para realizar peticiones HTTP/HTTPS
#include <WiFiClientSecure.h> // Cliente seguro para HTTPS (TLS)

// ====== CONFIGURACIÓN WIFI ======
const char* ssid = "";        // Nombre de la red WiFi
const char* password = "";    // Contraseña de la red WiFi

// ====== CONFIGURACIÓN MQTT ======
const char* mqtt_server = ""; // Dirección del broker MQTT
const int   mqtt_port   = "";   // Puerto del broker MQTT (ej. 1883)
const char* topic       = ""; // Tópico donde se publican los datos

WiFiClient espClient;
PubSubClient client(espClient);

// ====== CONFIGURACIÓN INFLUXDB CLOUD ======
// Organización: Ultra bajo voltaje
// Bucket: sensor_ultrasonico
const char* influxUrl =
  "https://us-east-1-1.aws.cloud2.influxdata.com/api/v2/write?orgID=3fa9716ff5ac89f0&bucket=sensor_ultrasonico&precision=s";

const char* influxToken = ""; // Token de autenticación para la API de InfluxDB

// ====== CONFIGURACIÓN SENSOR HC-SR04 ======
#define TRIG_PIN 5   // Pin de salida para enviar el pulso ultrasónico
#define ECHO_PIN 18  // Pin de entrada para recibir el eco

// Frecuencia de muestreo en milisegundos (10000 ms = 10 segundos)
const unsigned long SAMPLE_INTERVAL_MS = 10000;

// ---------- FUNCIÓN DE MEDICIÓN ----------
/*
  Esta función mide la distancia utilizando el sensor ultrasónico HC-SR04.
  Envía un pulso de activación y calcula el tiempo que tarda en regresar el eco,
  convirtiéndolo a distancia en centímetros.
*/
float medirDistanciaCm() {

  // Inicializa el pin TRIG en bajo
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);

  // Envía un pulso de 10 microsegundos
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // Mide el tiempo del eco (timeout reducido para evitar bloqueos largos)
  long t = pulseIn(ECHO_PIN, HIGH, 15000);

  // Si no hay respuesta del sensor, retorna valor inválido
  if (t == 0) return -1;

  // Convierte el tiempo a distancia (cm)
  // 0.0343 cm/us es la velocidad del sonido
  return (t * 0.0343f) / 2.0f;
}

// ---------- CONEXIÓN WIFI ----------
/*
  Establece la conexión WiFi y maneja reintentos en caso de fallo.
*/
void connectWiFi() {

  WiFi.mode(WIFI_STA); // Configura el ESP32 como estación
  WiFi.begin(ssid, password);

  Serial.print("Conectando a WiFi");

  unsigned long start = millis();

  // Espera conexión con reintentos cada 20 segundos
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");

    if (millis() - start > 20000) {
      Serial.println("\nReintentando WiFi...");
      WiFi.disconnect(true);
      delay(500);
      WiFi.begin(ssid, password);
      start = millis();
      Serial.print("Conectando a WiFi");
    }
  }

  Serial.println("\nWiFi conectado");
  Serial.print("IP: ");
  Serial.println(WiFi.localIP());
}

/*
  Verifica el estado de la conexión WiFi y reconecta si es necesario.
*/
void ensureWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  Serial.println("WiFi desconectado. Reconectando...");
  connectWiFi();
}

// ---------- CONEXIÓN MQTT ----------
/*
  Establece conexión con el broker MQTT e incluye:
  - Identificador único del cliente
  - Mensaje Last Will (estado offline)
*/
void connectMQTT() {

  client.setServer(mqtt_server, mqtt_port);
  client.setKeepAlive(60);

  while (!client.connected()) {
    Serial.print("Conectando a MQTT...");

    // Genera ID único basado en la MAC del ESP32
    String clientId = "ESP32_Dist_";
    clientId += String((uint32_t)ESP.getEfuseMac(), HEX);

    // Configuración de Last Will (LWT)
    const char* willTopic = "esp32/status";
    const char* willMsg   = "offline";

    if (client.connect(clientId.c_str(), willTopic, 0, true, willMsg)) {
      Serial.println("conectado");

      // Publica estado online
      client.publish("esp32/status", "online", true);

    } else {
      Serial.print("falló rc=");
      Serial.println(client.state());
      delay(2000);
    }
  }
}

/*
  Verifica conexión MQTT y reconecta si es necesario.
*/
void ensureMQTT() {
  if (client.connected()) return;

  Serial.println("MQTT desconectado. Reconectando...");
  connectMQTT();
}

// ---------- ENVÍO A INFLUXDB ----------
/*
  Envía los datos de distancia a InfluxDB Cloud mediante HTTPS.
  Utiliza el formato Line Protocol.
*/
void enviarAInflux(float distancia) {

  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClientSecure secureClient;
  secureClient.setInsecure(); // Se omite validación de certificado (modo práctica)

  HTTPClient https;

  // Inicializa conexión HTTPS
  if (!https.begin(secureClient, influxUrl)) {
    Serial.println("Error iniciando conexion HTTPS con InfluxDB");
    return;
  }

  // Cabeceras necesarias
  https.addHeader("Authorization", String("Token ") + influxToken);
  https.addHeader("Content-Type", "text/plain; charset=utf-8");
  https.addHeader("Accept", "application/json");

  // Formato Line Protocol
  String body = "distancia_sensor,dispositivo=ESP32 valor=" + String(distancia, 1);

  int httpCode = https.POST(body);

  Serial.print("Influx HTTP code: ");
  Serial.println(httpCode);

  if (httpCode == 204) {
    Serial.println("OK Influx");
  } else if (httpCode > 0) {
    String response = https.getString();
    Serial.println(response);
  } else {
    Serial.print("Error HTTPS: ");
    Serial.println(https.errorToString(httpCode));
  }

  https.end();
}

// ---------- SETUP ----------
/*
  Inicializa el sistema: pines, WiFi y MQTT.
*/
void setup() {

  Serial.begin(115200);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  connectWiFi();
  connectMQTT();

  Serial.println("Sistema listo: enviando datos por MQTT e InfluxDB");
}

// Control de tiempo de muestreo
unsigned long lastSample = 0;

// ---------- LOOP PRINCIPAL ----------
/*
  Ejecuta el ciclo principal:
  - Mantiene conexiones activas
  - Realiza mediciones periódicas
  - Publica en MQTT
  - Envía a InfluxDB
*/
void loop() {

  ensureWiFi();
  ensureMQTT();
  client.loop();

  unsigned long now = millis();

  if (now - lastSample >= SAMPLE_INTERVAL_MS) {
    lastSample = now;

    float distancia = medirDistanciaCm();

    if (distancia < 0) {
      Serial.println("Sin eco");
      return;
    }

    char msg[16];
    dtostrf(distancia, 0, 1, msg);

    // Publica en MQTT
    bool ok = client.publish(topic, msg);

    if (ok) {
      Serial.print("MQTT: ");
      Serial.println(msg);
    } else {
      Serial.println("Error publish()");
    }

    // Envía datos a InfluxDB
    enviarAInflux(distancia);
  }
}
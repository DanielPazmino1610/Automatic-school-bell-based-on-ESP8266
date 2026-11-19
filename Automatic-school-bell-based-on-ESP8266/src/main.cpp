#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <LiquidCrystal_I2C.h>
#include <NTPClient.h>
#include <ThreeWire.h>
#include <WiFiUdp.h>
#include <RtcDS1302.h>
#include <time.h>


/*
===============================================================================
                 SISTEMA AUTOMÁTICO DE TIMBRE ESCOLAR
===============================================================================

Descripción:
    Sistema basado en ESP8266 que controla automáticamente un timbre escolar
    mediante horarios programados.

    El dispositivo utiliza:
      - ESP8266 NodeMCU: unidad principal de control.
      - RTC DS1302: mantiene y proporciona la hora del sistema.
      - Wi-Fi / NTP: obtiene la hora oficial para sincronizar el RTC.
      - LCD I2C 16x2: muestra la fecha, hora y estado del sistema.
      - Módulo de relé: controla la activación del timbre.

Funcionamiento general:
    1. Al iniciar, el ESP8266 configura sus periféricos y establece conexión
       con la red Wi-Fi.
    2. Obtiene la hora mediante NTP y sincroniza el RTC DS1302.
    3. Consulta continuamente la hora del RTC para verificar los horarios.
    4. Activa el relé durante el tiempo establecido cuando coincide un horario.
    5. Al finalizar la jornada, muestra un mensaje y apaga la retroiluminación
       de la pantalla LCD.
    6. Realiza un reinicio programado a las 6:20 a. m. para iniciar una nueva
       jornada y actualizar la hora.

Consideraciones:
    - El RTC DS1302 debe disponer de batería para conservar la hora cuando
      el ESP8266 se encuentre apagado.
    - El funcionamiento de los horarios no debe depender permanentemente
      de la conexión a Internet.
    - El relé debe permanecer en estado seguro durante el arranque.
    - Los horarios deben configurarse correctamente antes de cargar el código.

===============================================================================
*/


// ============================================================================
// 1. CONFIGURACIÓN DE HORARIOS
// ============================================================================

/*
    Estructura que representa cada horario de activación del timbre.

    hora:   valor entre 0 y 23.
    minuto: valor entre 0 y 59.

    Se utiliza el formato de 24 horas.
*/

struct Horario {
    uint8_t hora;
    uint8_t minuto;
};

/*
    LISTA DE HORARIOS PROGRAMADOS

    Para modificar un horario:
        {hora, minuto}

    Ejemplos:
        {7, 30}  -> 7:30 a. m.
        {13, 15} -> 1:15 p. m.
        {14, 0}  -> 2:00 p. m.

    Para agregar un horario:
        Añadir una nueva línea dentro del arreglo.

    IMPORTANTE:
        Mantener los horarios en orden cronológico ascendente.
        No utilizar ceros iniciales en los valores numéricos.

    NOTA:
        Los horarios de medianoche deben ubicarse antes de los horarios
        de la mañana si se mantiene el orden cronológico del día.
*/

Horario horarios[] = { // AQUI PUEDE MODIFICAR LOS HORARIOS DEL TIMBRE AGREGANDO O ELIMINANDO LINEAS POR EJEMPLO: {7, 30} PARA LAS 7:30 A.M.

    {6, 30},
    {7, 25},
    {8, 20},
    {9, 15},
    {9, 50},
    {10, 45},
    {11, 40},
    {12, 35},
    {13, 30}

};

/*
    Cálculo automático de la cantidad de horarios registrados.

    No es necesario modificar esta variable cuando se agregan o eliminan
    horarios del arreglo.
*/

const uint8_t cantidadHorarios =
    sizeof(horarios) / sizeof(horarios[0]);


// ============================================================================
// 2. CONFIGURACIÓN Y CONTROL DEL TIMBRE
// ============================================================================

/*
    PIN_RELE:
        Pin del ESP8266 conectado a la entrada de control del módulo de relé.

    DURACION_TIMBRE:
        Tiempo durante el cual permanecerá activado el relé.
        Se expresa en milisegundos.

    IMPORTANTE:
        El ejemplo supone un relé activo en HIGH.
        Si el módulo trabaja con lógica activa en LOW, deben invertirse
        los estados de activación y desactivación.
*/

#define PIN_RELE D8

const unsigned long DURACION_TIMBRE = 3000;


// ---------------------------------------------------------------------------
// Variables de estado del timbre
// ---------------------------------------------------------------------------

// Indica si el relé se encuentra activado.
bool timbreActivo = false;

// Almacena el instante en que se activó el relé.
unsigned long tiempoActivacion = 0;


// ---------------------------------------------------------------------------
// Protección contra activaciones repetidas
// ---------------------------------------------------------------------------

/*
    Registra el último horario ejecutado.

    Evita que el timbre se active repetidamente durante el mismo minuto,
    debido a que la función de verificación se ejecuta continuamente.

    Se almacenan día, hora y minuto para diferenciar los distintos
    horarios de una misma jornada.
*/

int ultimoDiaActivacion = -1;
int ultimaHoraActivacion = -1;
int ultimoMinutoActivacion = -1;


// ---------------------------------------------------------------------------
// Variables de control de la pantalla LCD y la jornada
// ---------------------------------------------------------------------------

// Indica si la retroiluminación de la pantalla fue apagada.
bool pantallaApagada = false;

// Indica si el reinicio programado ya fue ejecutado.
bool reinicioEjecutado = false;

// Indica si se activó el último horario de la jornada.
bool ultimoHorarioEjecutado = false;


// ============================================================================
// 3. CONFIGURACIÓN DE LA PANTALLA LCD
// ============================================================================

/*
    Inicialización de la pantalla LCD mediante comunicación I2C.

    Parámetros:
        0x27 -> Dirección I2C del módulo LCD.
        16   -> Número de columnas.
        2    -> Número de filas.

    Si la pantalla utiliza otra dirección I2C, se debe modificar el primer
    parámetro.
*/

LiquidCrystal_I2C lcd(0x27, 16, 2);


// ============================================================================
// 4. CONFIGURACIÓN DE LA CONEXIÓN WI-FI
// ============================================================================

/*
    Credenciales de la red inalámbrica.

    IMPORTANTE:
        Reemplazar los valores de ejemplo por el nombre y la contraseña
        de la red Wi-Fi donde funcionará el dispositivo.

        La conexión se utiliza para obtener la hora mediante el servidor NTP.
        Si no hay conexión a Internet, el RTC debe permitir continuar
        trabajando con la última hora almacenada.
*/

const char* ssid = "NOMBRE_DE_TU_RED_WIFI";
const char* password = "CONTRASENA_DE_TU_RED";


// ============================================================================
// 5. CONFIGURACIÓN DEL SERVIDOR NTP
// ============================================================================

/*
    NTP (Network Time Protocol):
        Permite obtener la hora oficial a través de Internet.

    Se utiliza para sincronizar el reloj RTC DS1302.

    Parámetros:
        pool.ntp.org -> Servidor de tiempo.
        -18000       -> Diferencia UTC-5 correspondiente a Colombia.
        60000        -> Intervalo de actualización de 60 segundos.
*/

WiFiUDP ntpUDP;

NTPClient timeClient(
    ntpUDP,
    "pool.ntp.org",
    -18000,
    60000
);


// ============================================================================
// 6. CONFIGURACIÓN DEL RELOJ RTC DS1302
// ============================================================================

/*
    Asignación de pines del módulo RTC DS1302.

    DAT -> Comunicación de datos.
    CLK -> Señal de reloj.
    RST -> Habilitación / reinicio de comunicación.

    Los pines deben coincidir con las conexiones físicas del circuito.
*/

#define RTC_DAT D7
#define RTC_CLK D5
#define RTC_RST D6


// ---------------------------------------------------------------------------
// Inicialización de la comunicación con el RTC
// ---------------------------------------------------------------------------

ThreeWire myWire(RTC_DAT, RTC_CLK, RTC_RST);

RtcDS1302<ThreeWire> Rtc(myWire);


// ============================================================================
// 7. DECLARACIÓN DE FUNCIONES
// ============================================================================

/*
    Se declaran las funciones que se implementarán posteriormente.
    Esto permite organizar el código y utilizar las funciones antes
    de escribir su implementación completa.
*/


// Obtiene la hora NTP y sincroniza el reloj RTC DS1302.
bool sincronizarRTCconNTP();


// Controla la activación y desactivación del relé.
void controlarTimbre();


// Consulta el RTC y verifica si coincide con algún horario programado.
void verificarHorario();


// Ejecuta el reinicio diario a la hora establecida.
void reinicioProgramado(uint8_t horaActual, uint8_t minutoActual);


void setup() {
  
    // ==================================================
    // ETAPA 0: INICIALIZACIÓN DE LA PANTALLA LCD
    // Enciende la retroiluminación y muestra el mensaje
    // inicial del sistema.
    // ==================================================

    lcd.init();
    lcd.backlight();

    lcd.setCursor(5, 0);
    lcd.print("TIMBRE");

    lcd.setCursor(5, 1);
    lcd.print("ESCOLAR");

    Serial.println("[LCD] Pantalla inicializada.");
    pinMode(PIN_RELE, OUTPUT);
    digitalWrite(PIN_RELE, LOW);
    // ==================================================
    // ETAPA 1: INICIALIZACIÓN DEL MONITOR SERIAL
    // Permite visualizar mensajes y depurar el sistema.
    // ==================================================

    Serial.begin(115200);
    delay(1000);

    Serial.println();
    Serial.println("================================");
    Serial.println("     TIMBRE ESCOLAR ESP8266");
    Serial.println("================================");


    // ==================================================
    // ETAPA 2: INICIALIZACIÓN DEL RTC DS1302
    // Prepara el módulo para consultar y almacenar la hora.
    // ==================================================

    Rtc.Begin();

    Serial.println("[RTC] Modulo inicializado.");

    if (Rtc.GetIsWriteProtected()) {
    Serial.println("El DS1302 está protegido contra escritura. Desactivando protección...");
    Rtc.SetIsWriteProtected(false);
    }

    if (!Rtc.GetIsRunning()) {
    Serial.println("El DS1302 no estaba corriendo. Iniciando reloj...");
    Rtc.SetIsRunning(true);
    }

    // ==================================================
    // ETAPA 3: CONEXIÓN A LA RED WI-FI
    // Conecta el ESP8266 a Internet para obtener la hora NTP.
    // ==================================================

    Serial.println();
    Serial.print("[WIFI] Conectando a: ");
    Serial.println(ssid);

    WiFi.begin(ssid, password);
    
    unsigned long tiempoInicio = millis();

    while (WiFi.status() != WL_CONNECTED &&millis() - tiempoInicio < 10000) {
        delay(500);
        Serial.print(".");
    }

    Serial.println();
    Serial.println("[WIFI] Conexion establecida.");

    Serial.print("[WIFI] Direccion IP: ");
    Serial.println(WiFi.localIP());


    // ==================================================
    // ETAPA 4: SINCRONIZACIÓN DE FECHA Y HORA
    // Obtiene la hora del servidor NTP y la almacena
    // en el RTC DS1302 utilizando la zona horaria UTC-5.
    // ==================================================

    if (WiFi.status() == WL_CONNECTED) {

    timeClient.begin();
    timeClient.forceUpdate();
        if (sincronizarRTCconNTP()) {
        Serial.println("RTC actualizado correctamente.");
    } else {
        Serial.println("Error al actualizar el RTC.");
    }
} else {
    Serial.println("NTP no disponible. Se utilizara el DS1302.");
}

    // ==================================================
    // INICIALIZACIÓN COMPLETADA
    // ==================================================

    Serial.println();
    Serial.println("[SISTEMA] Inicializacion completada.");
    Serial.println("================================");
    lcd.clear();
}



void loop() {
verificarHorario();
controlarTimbre();
}



bool sincronizarRTCconNTP() {

    // ---------------------------------------------
    // 1. Verificar conexion Wi-Fi
    // ---------------------------------------------

    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("ERROR: No hay conexion Wi-Fi.");
        return false;
    }

    Serial.println("Consultando servidor NTP...");


    // ---------------------------------------------
    // 2. Obtener fecha y hora NTP
    // ---------------------------------------------

    if (!timeClient.forceUpdate()) {
        Serial.println("ERROR: No se pudo obtener la hora NTP.");
        return false;
    }

    unsigned long epochTime = timeClient.getEpochTime();

    Serial.print("Epoch Time: ");
    Serial.println(epochTime);

    // Validar timestamp
    if (epochTime < 1700000000UL) {
        Serial.println("ERROR: Fecha NTP no valida.");
        return false;
    }


    // ---------------------------------------------
    // 3. Convertir Epoch usando time.h
    // ---------------------------------------------

    time_t tiempo = (time_t)epochTime;

    // Convertir a estructura de fecha y hora
    struct tm *fecha = gmtime(&tiempo);

    if (fecha == nullptr) {
        Serial.println("ERROR: No se pudo convertir Epoch.");
        return false;
    }

    // Construir fecha y hora para el DS1302
    RtcDateTime fechaHora(
        fecha->tm_year + 1900,
        fecha->tm_mon + 1,
        fecha->tm_mday,
        fecha->tm_hour,
        fecha->tm_min,
        fecha->tm_sec
    );

    // Mostrar fecha y hora obtenidas
    Serial.printf(
        "Fecha NTP: %02d/%02d/%04d\n",
        fecha->tm_mday,
        fecha->tm_mon + 1,
        fecha->tm_year + 1900
    );

    Serial.printf(
        "Hora NTP: %02d:%02d:%02d\n",
        fecha->tm_hour,
        fecha->tm_min,
        fecha->tm_sec
    );


    // ---------------------------------------------
    // 4. Almacenar fecha y hora en DS1302
    // ---------------------------------------------

    Rtc.SetDateTime(fechaHora);

    Serial.println("Fecha y hora almacenadas en DS1302.");


    // ---------------------------------------------
    // 5. Verificar lectura del RTC
    // ---------------------------------------------

    RtcDateTime lecturaRTC = Rtc.GetDateTime();

    if (!lecturaRTC.IsValid()) {
        Serial.println("ERROR: Lectura del RTC no valida.");
        return false;
    }

    char fechaString[25];

    snprintf(
        fechaString,
        sizeof(fechaString),
        "%02u/%02u/%04u %02u:%02u:%02u",
        lecturaRTC.Day(),
        lecturaRTC.Month(),
        lecturaRTC.Year(),
        lecturaRTC.Hour(),
        lecturaRTC.Minute(),
        lecturaRTC.Second()
    );

    Serial.print("Fecha y hora RTC: ");
    Serial.println(fechaString);

    Serial.println("Sincronizacion completada.");

    return true;
}
void controlarTimbre() {

    if (timbreActivo &&
        millis() - tiempoActivacion >= DURACION_TIMBRE) {

        digitalWrite(PIN_RELE, LOW);
        timbreActivo = false;

        Serial.println("Timbre DESACTIVADO");

        // Comprobar si fue el último horario
        if (ultimoHorarioEjecutado) {

            Serial.println("Ultimo horario del dia");
            Serial.println("Apagando pantalla LCD");

            lcd.clear();
            lcd.setCursor(0, 0);
            lcd.print("Ultimo horario");

            lcd.setCursor(0, 1);
            lcd.print("Hasta manana");

            delay(3000);

            lcd.noBacklight();

            pantallaApagada = true;
            ultimoHorarioEjecutado = false;
        }
    }
}
void verificarHorario() {

    // ----------------------- 1. LEER RTC
    RtcDateTime ahora = Rtc.GetDateTime();

    // Verificar validez de la fecha y hora
    if (!ahora.IsValid()) {
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Error en RTC");
        return;
    }

    // ----------------------- 2. ACTUALIZAR LCD

    lcd.setCursor(0, 0);

    // Fecha DD/MM/AAAA
    if (ahora.Day() < 10) lcd.print("0");
    lcd.print(ahora.Day());
    lcd.print("/");

    if (ahora.Month() < 10) lcd.print("0");
    lcd.print(ahora.Month());
    lcd.print("/");

    lcd.print(ahora.Year());

    lcd.setCursor(0, 1);

    // Hora HH:MM:SS
    if (ahora.Hour() < 10) lcd.print("0");
    lcd.print(ahora.Hour());
    lcd.print(":");

    if (ahora.Minute() < 10) lcd.print("0");
    lcd.print(ahora.Minute());
    lcd.print(":");

    if (ahora.Second() < 10) lcd.print("0");
    lcd.print(ahora.Second());


    // ----------------------- 3. OBTENER DATOS PARA COMPARACIÓN

    uint8_t horaActual = ahora.Hour();
    uint8_t minutoActual = ahora.Minute();
    uint8_t diaSemana = ahora.DayOfWeek();


    // ----------------------- 4. VALIDAR DÍA DE LA SEMANA

    // Domingo = 0 | Sábado = 6

    if (diaSemana == 0 || diaSemana == 6) {
        return;
    }


    // ----------------------- 5. COMPARAR HORARIOS
    for (uint8_t i = 0; i < cantidadHorarios; i++) {

        if (horaActual == horarios[i].hora &&
            minutoActual == horarios[i].minuto) {

            // Evitar activaciones repetidas
            if (ultimoDiaActivacion != ahora.Day() ||
                ultimaHoraActivacion != horaActual ||
                ultimoMinutoActivacion != minutoActual) { 

                ultimoDiaActivacion = ahora.Day();
                ultimaHoraActivacion = horaActual;
                ultimoMinutoActivacion = minutoActual;

                // Activar relé
                digitalWrite(PIN_RELE, HIGH);

                timbreActivo = true;
                tiempoActivacion = millis();

                if (i == cantidadHorarios - 1) {
                    ultimoHorarioEjecutado = true;
                }

                Serial.println("¡TIMBRE ACTIVADO!");
            }

            break;
        }
    }
    // ----------------------- 6. REINICIO PROGRAMADO
    reinicioProgramado(horaActual, minutoActual);
}
void reinicioProgramado(uint8_t horaActual, uint8_t minutoActual) {


    // Reiniciar una sola vez al día
    if (horaActual == 6 && minutoActual == 25 &&
        !reinicioEjecutado) {

        reinicioEjecutado = true;

        Serial.println("Reinicio programado");

        digitalWrite(PIN_RELE, LOW);

        lcd.backlight();
        lcd.clear();
        lcd.setCursor(0, 0);
        lcd.print("Reiniciando...");

        delay(30000);

        ESP.restart();
    }

    // Habilitar nuevamente el reinicio para el siguiente día
    if (horaActual != 6 || minutoActual != 25) {
        reinicioEjecutado = false;
    }
}
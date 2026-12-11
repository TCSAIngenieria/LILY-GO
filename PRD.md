# Documento de Requisitos de Producto (PRD) - LILY-GO Telemetry Device

Este documento detalla los requisitos, arquitectura, componentes y especificaciones del firmware para el dispositivo de telemetría y monitoreo **LILY-GO** (basado en el microcontrolador ESP32 y el módem celular SIM7000).

## 1. Introducción y Objetivos
El objetivo principal del dispositivo es recopilar datos de múltiples fuentes de sensores industriales y ambientales, procesarlos localmente y transmitirlos de manera confiable a un broker centralizado MQTT a través de una arquitectura de red dual inteligente (WiFi y GPRS celular).

El dispositivo está diseñado para operar en entornos remotos o móviles donde la conectividad puede ser inestable, ofreciendo mecanismos avanzados de almacenamiento persistente local, geolocalización y tolerancia a fallos.

## 2. Arquitectura de Bloques del Sistema

El siguiente diagrama ilustra el flujo de datos entre los distintos módulos de hardware controlados por el firmware:

```mermaid
graph TD
    subgraph Sensores e Inputs
        DS[Sensor DS18B20 Temperatura]
        EXP[Placa Expansora Serial UART2]
        MB[Dispositivos Modbus RTU]
        BLE[Sensores BLE Moko L02S/PaPeR/H4Pro]
        ADC[ADC Interno de 2 Canales: GPIO34/GPIO39]
    end

    subgraph Core CPU
        ESP32[Microcontrolador ESP32]
        NVS[Memoria Flash NVS - Preferences]
        WDT[Watchdog Hardware 120s]
    end

    subgraph Canales de Salida
        WiFi[Conectividad WiFi]
        GPRS[Módem SIM7000 GPRS]
        GPS[Módulo GNSS / GPS]
        MQTT[Broker MQTT Centralizado]
    end

    DS -->|1-Wire| ESP32
    EXP -->|UART2 Rx/Tx| ESP32
    MB -->|Modbus RTU UART2| ESP32
    BLE -->|Bluetooth Low Energy| ESP32
    ADC -->|Señales Analógicas| ESP32
    
    ESP32 <-->|Lectura/Escritura| NVS
    ESP32 -->|Alimentación WDT| WDT
    
    ESP32 -->|Fallback WiFi| WiFi
    ESP32 -->|Fallback Datos| GPRS
    ESP32 -->|Coordenadas| GPS
    
    WiFi -->|JSON Payload| MQTT
    GPRS -->|JSON Payload| MQTT
```

## 3. Requisitos de Hardware y Conectividad

### 3.1 Procesador y Almacenamiento
*   **Microcontrolador:** ESP32 (Soporte Dual Core, temporizador por hardware, bajo consumo).
*   **Watchdog por Hardware:** Watchdog Timer (WDT) configurado a **120 segundos** para reinicio en caso de cuelgues de red o del procesador.
*   **Persistencia (NVS):** Uso de la biblioteca `Preferences` para el almacenamiento en memoria Flash de la configuración persistente (SSID, contraseña, IP del Broker, APN, ID del equipo, calibración del ADC y habilitaciones de módulos).

### 3.2 Modos de Conectividad de Red y AP Bridge (Smart Switching)
El firmware gestiona dos interfaces de red físicas (WiFi y GPRS celular) y permite tres modos de conectividad mediante el parámetro `en_wifi` persistido en la flash NVS:
1.  **Modo 0 (WiFi Deshabilitado):** La radio WiFi se apaga por completo. El canal de comunicación de telemetría y diagnóstico del dispositivo opera única y exclusivamente a través del módem celular GPRS (SIM7000).
2.  **Modo 1 (WiFi Cliente / STA):** Es el modo preferido para comunicación de bajo costo. El equipo actúa como cliente (STA) e intenta conectarse a la red WiFi local cuyas credenciales se encuentran en la flash. Si la conexión WiFi o al Broker MQTT falla, conmuta automáticamente a la red móvil GPRS como respaldo de datos.
3.  **Modo 2 (AP Bridge / SoftAP):** El equipo actúa como Hub o Gateway local (ver Sección 6), levantando una red WiFi local oculta para recibir y retransmitir los datos de hasta 10 estaciones NodeMCU cliente. En este modo, el canal de salida al Broker MQTT externo se rutea permanentemente por el módem celular GPRS.
4.  **Monitoreo de Enlace:** En caso de que se pierda la conexión MQTT por más de **5 minutos** (MQTT_TIMEOUT), el sistema fuerza un ciclo de reconexión profunda o reinicio de los periféricos asociados.

## 4. Módulos y Funcionalidades del Firmware

El dispositivo cuenta con un diseño de firmware modular habilitable bajo demanda mediante comandos de configuración:

### 4.1 Sensor Local 1-Wire (DS18B20)
*   Monitoreo directo de temperatura ambiente o de fluidos.
*   *Exclusión:* Se lee de manera periódica cada 5 segundos si está habilitado mediante `en_sensor=1`.

### 4.2 Puerto Serial Secundario y Placa Expansora
*   UART2 dedicada (Pines RX=GPIO32, TX=GPIO33) a una tasa por defecto de 4800 baudios.
*   Permite enviar tramas crudas hacia la expansora y recolectar las respuestas estructuradas en variables indexadas del sistema (`S0` a `S15`).
*   Se incluye un comando de reinicio físico de la expansora (`DVL+EXP_RESET`) mediante el pin `SENSOR_POWER_PIN`.

### 4.3 Red de Sensores Bluetooth (BLE Moko)
*   V07.23.00: escaneo asíncrono de balizas BLE con ventanas consecutivas de 5 segundos. `onScanEnd` avisa al loop, que consolida las lecturas y solicita la siguiente ventana. Se mantienen escaneo activo, intervalo de 100 ms y escucha de 99 ms; WiFi/BLE comparten la radio, sin garantía de recepción continua. Se conserva el timeout de fin de escaneo y la espera de 30 s tras un fallo de arranque de Develoment, sin agregar recuperación nueva.
*   Decodificación nativa de tramas propietarias del fabricante **Moko** (modelos de sensores `L02S`, `PaPeR`, `H4Pro` y `MOKO Door`).
*   En H4 Pro, el anuncio cuyo nombre contiene `DVL`, `PaPeR` o `MK` queda asociado a la MAC en una caché LRU persistente de 32 dispositivos y habilita la publicación de todas sus tramas válidas (`0x40`, `0x50`, `0x60` y `0x70`). Para evitar sobreescrituras en el broker/servidor, los sensores multi-UUID resuelven el subtópico descriptivo por UUID (`DVL/LILY-GO/<ID>/BLE/<MAC>/INFO`, `/IBEACON`, `/ACCEL`, `/TH`), mientras que los mono-UUID (`EA01` y `620A`) conservan `DVL/LILY-GO/<ID>/BLE/<MAC>`.
*   La telemetría BLE conserva en RAM la última lectura de cada combinación `MAC + frameType + UUID` recibida por el loop durante el período. Publica al cumplirse `DVL+STIME` y limpia la lista del período: una lectura de la primera ventana se conserva hasta el envío aunque el sensor no reaparezca; un período sin nuevas lecturas no repite el anterior. No se calculan promedios ni se acumulan todas las muestras.
*   Para cualquier parser con puerta válida (actualmente EA01 y MOKO Door 620A), la primera lectura establece una referencia por MAC sin publicación inmediata. Las siguientes transiciones se publican sin esperar STIME; el reporte periódico también incluye el estado de puerta. El JSON conserva `door` (`0` cerrado, `1` abierto) y `door_open` (`false`/`true`).
*   Como en el stash, se conserva solo el último cambio pendiente por MAC/tipo/UUID hasta que lo procesa el loop; no hay FIFO de transiciones. La primera lectura establece referencia sin envío inmediato. Si se reciben apertura y cierre antes de procesarlos, el cierre reemplaza la apertura pendiente. Deshabilitar BLE limpia cambios, referencias y telemetría pendiente.
*   El loop publica los últimos cambios pendientes y atiende STIME de forma independiente. Un cambio y el vencimiento de STIME pueden generar dos reportes: uno de cambio y otro periódico.
*   Tanto en cambios de puerta como en reportes periódicos, `date` corresponde al armado del JSON. MQTT/JSON/Flash se ejecutan desde el loop. Sin MQTT, se usa la cola Flash existente. Este mecanismo no garantiza conservar transiciones intermedias ni recibir todos los anuncios o entregar MQTT ante fallos de transporte; el filtro de duplicados de radio se conserva.
*   `DVL+DBG_BLE=0/1/2` y `DVL+QDBG_BLE` controlan diagnóstico persistido en NVM: 0 apagado salvo errores, 1 muestra una línea por MAC aceptada de una ventana cada 15 s, 2 agrega BLE visibles por MAC/ventana sin tope de MAC. EA01 conserva `battery_mv`; el parser tentativo de manufacturer data de 7 bytes queda deshabilitado como en el stash.
*   No se modifica `MotorEventos` ni sus reglas, temporizadores o tratamiento de lecturas. Su llamada existente recibe la última lectura por MAC/tipo/UUID al cerrar cada escaneo, independientemente de STIME; las publicaciones por cambio no alimentan una ruta nueva de eventos. Las ventanas consecutivas aumentan la frecuencia de esas lecturas.
*   Extracción dinámica de: tensión de batería de los tags en mV, temperatura, humedad relativa, estado de movimiento, aceleración en 3 ejes (X, Y, Z) e información de proximidad (UUID/Major/Minor).

### 4.3.1 Batería BLE: tensión original para cálculo en plataforma

La Lily extrae y publica `battery_mv` en EA01/LS02, FEAB/H4 (tramas
0x40/0x60/0x70) y Manufacturer 620A/Door. Se conserva el valor original del
anuncio, sin curvas, porcentajes, compensaciones ni límites por química.
Si la tensión representa un conjunto de pilas, se publica la tensión del conjunto.
El servicio BLE no se usa para asumir la química, cantidad o formato de las pilas.
La plataforma asocia cada sensor a sus pilas y calcula el porcentaje.

El JSON BLE deja de publicar `% bat` y `battery_valid`. `battery_mv` se publica
si es distinto de 0 y `0xFFFF`; si la trama no informa tensión se omite. H4 0x50
no informa ni hereda batería de otras tramas. Ejemplos: 2982, 2996, 3100 y
3608 mV se publican tal como llegan, sin descartarlos por superar un perfil.
No se inventa un valor cuando no hay tensión. Un anuncio configurado para
entregar porcentaje en lugar de mV requiere identificar y adaptar ese modo;
el parser actual espera tensión en los campos de batería soportados.

Se eliminan del firmware los perfiles, tablas, interpolación, estimación y
campos internos `batteryLevel`/`batteryValid`. Esta decisión forma parte de
V07.23.00 local, aún sin publicar. Se conservan escaneo, STIME, publicaciones por
cambio de puerta y el resto del comportamiento BLE.

**Integración con eventos:** `MotorEventos.cpp/.h`, firmas y unidades no cambian.
La llamada BLE conserva temperatura, humedad, puerta y movimiento; para el
argumento histórico de batería pasa 0, que la función existente ignora como
actualización (`bat > 0`). Ese argumento no representa una batería real al 0 %.
`BLE_BAT` sigue definido por compatibilidad, pero ya no recibe porcentaje de
los sensores. El motor no tiene un indicador de ausencia para ese campo: una
entrada nueva conserva el valor inicial 0, que una regla podría evaluar.
Las reglas locales que usen `BLE_BAT` deben revisarse con el autor del motor;
los cálculos y alertas de batería se trasladan a la plataforma. No se sustituyen
porcentajes por mV en una regla existente ni se altera el desarrollo de eventos.

### 4.4 Canal de Telemetría Modbus RTU
*   Implementación de comandos Modbus Master sobre el puerto serial secundario.
*   Permite configurar hasta **25 consultas** (`idx` 1-25), ejecutadas secuencialmente: una cada 2 segundos como mínimo y 200 ms de espera de respuesta. Cada consulta identifica ID de esclavo, función, dirección inicial y cantidad.
*   Cada consulta conserva su última respuesta válida en RAM y publica un JSON por `idx` cuando se cumple `DVL+STIME`. Se siguen consultando los esclavos entre publicaciones, pero las respuestas intermedias no se publican. Con MQTT conectado, el reporte periódico se publica directamente; sin conexión, se guarda en la cola flash existente. El keep-alive tiene su intervalo independiente mediante `DVL+SKA`.
*   Baud compartido de UART2 mediante `DVL+SBAUD`; paridad Modbus persistente mediante `DVL+SPARITY_MODBUS=NONE|EVEN|ODD`, consultable con `DVL+QPARITY_MODBUS`. Cada comando conserva el otro parámetro. Modbus utiliza 8N1, 8E1 u 8O1; serial común utiliza 8N1.
*   Conserva en RAM la última respuesta válida de cada consulta, sus datos y fecha UTC de recepción. Los fallos de lectura no reemplazan estos valores. Reiniciar, reconfigurar o borrar una consulta limpia su lectura; cambiar baud o paridad limpia las lecturas de todas las consultas. Los paquetes históricos guardados en flash se conservan.
*   *Exclusión Mutua:* La habilitación de Modbus (`en_modbus=1`) apaga de forma segura el módulo Serial Secundario ordinario para evitar conflictos en la UART2 compartida.

### 4.5 Módulo de Lectura Analógica (ADC)
*   Monitoreo de **2 canales analógicos** independientes: ADC0 en GPIO34 y ADC1 en GPIO39.
*   **Calibración Dinámica:** Factores de conversión lineales e individuales (pendiente $m$ y offset $p$) mediante la fórmula:
    
    `Valor Calibrado = (Lectura Cruda * m) + p`
*   **Filtros de Descarte:** Umbrales mínimos configurables. Si la lectura es inferior a un valor umbral, el firmware la sustituye por un valor estático por defecto (útil para eliminar ruido en cero).
*   **Alisado (Promedio Móvil):** Muestreo acumulado (por defecto de 50 mediciones) antes de publicar un dato estabilizado.

### 4.6 Motor de Eventos Programable (Micro-PLC)
*   Evaluador determinístico de **4 reglas** (`EV0` a `EV3`) ejecutado cada `100 ms` con persistencia en Flash NVS (`Preferences`) y temporizador de confirmación continua **TON** (`0` a `86400` segundos).
*   **Fuentes soportadas (`<src>`):**
    *   Alimentación y ADC: `VPRIN` (`GPIO36`), `VBACK` (`GPIO35`), `ADC0` (`GPIO34`), `ADC1` (`GPIO39`).
    *   Digitales y enlace: `DI1` (`GPIO13`), `DI2` (`GPIO14`), `COMM` (estado MQTT).
    *   Sensores cableados: `TEMP` (DS18B20) y `S0`..`S15` (expansora serial).
    *   Sensores inalámbricos BLE Moko (con filtrado opcional por dirección MAC completa o últimos 4 caracteres hex `:<mac>`): `BLE_DOOR[:<mac>]`, `BLE_MOV[:<mac>]`, `BLE_TEMP[:<mac>]`, `BLE_HUM[:<mac>]`, `BLE_BAT[:<mac>]`.
    *   Salud ESP32: `TEMP_MCU`, `HEAP`, `BTN` (`GPIO0`).
    *   Disparadores horarios (`DT0` a `DT3` configurables por `DVL+SDT=<0..3>,<fecha_hora|0>[,<tz>]`): admiten fecha puntual (`YYYY-MM-DD HH:MM:SS`), horario diario (`HH:MM:SS`), comodines (`*`) y franja horaria opcional `,<tz>` respecto a UTC (`-12`..`+14`, ej. `-3`, default `0` = UTC), manteniendo el RTC y MQTT en UTC.
*   **Acciones y rearme:** `MQTT`, `OUT:<pin>:HIGH`, `OUT:<pin>:LOW`, `OUT:<pin>:PULSE:<seg>`, `CYCLE_PWR` (`GPIO23`) y `RESTART`; con modos `ONESHOT` y `REPEAT:<seg>`. Configurables mediante `DVL+SEVT`, `DVL+QEVT` y `DVL+EVT_STATUS`.

### 4.7 Sincronización de Reloj UTC (`ClockSync`)
*   Módulo unificado (`ClockSync.h/.cpp`) encargado de mantener el RTC del ESP32 estrictamente en **UTC** sin depender de `+CCLK` ni zonas horarias NITZ locales del módem.
*   En modo celular (`GSM`) opera de forma **no bloqueante** con jerarquía de fuentes `RED (*PSUTTZ) < GPS < NTP (+CNTP modo 1)`. Al validar `+CNTP:` vía URC en UTC puro, aplica reintento cada `60 s` ante fallo y resincronización cada `8 horas` tras éxito. En modo `WiFi` opera en paralelo mediante `updateClockFromNTP_wifi()` en `Fechayhora.cpp`.

## 5. Protocolo de Telemetría (MQTT JSON Payloads)

Todos los reportes periódicos enviados al Broker MQTT (tópico base: `DVL/LILY-GO/<ID_LILY>`) se estructuran en formato JSON. Dependiendo de los módulos activos, el firmware transmite diferentes payloads:

### 5.1 Payload Estándar / Serial Secundario
```json
{
  "topic": "DVL/LILY-GO/OBU_123",
  "ident": "OBU_123",
  "S0": "12.5",
  "S1": "45.0",
  ...
  "S15": "0.0",
  "date": "2026-06-04 16:04:00",
  "latitud": "-34.6037",
  "longitud": "-58.3816",
  "index": 482
}
```

### 5.2 Payload Modbus RTU
```json
{
  "topic": "DVL/LILY-GO/OBU_123/MODBUS/3",
  "ident": "OBU_123",
  "baud": 4800,
  "paridad": "EVEN",
  "consulta": "01 03 00 24 00 02 84 00",
  "respuesta": "01 03 04 17 EB 06 99 4C 79",
  "datos_hexa": "17EB0699",
  "date_respuesta": "2026-06-04 16:03:55",
  "date": "2026-06-04 16:04:00",
  "latitud": "-34.6037",
  "longitud": "-58.3816",
  "index": 483
}
```

Cada consulta configurada se publica por separado en
`DVL/LILY-GO/<ID_LILY>/MODBUS/<idx>`. El sufijo es la ranura de consulta,
no el ID del dispositivo. En el ejemplo, idx 3 consulta al dispositivo ID 1.
Consultas idénticas o dirigidas al mismo dispositivo tienen mensajes independientes.
El receptor debe adaptar su interpretación de los tópicos y campos al nuevo formato;
los paquetes históricos pendientes conservan el formato con que fueron guardados.

`consulta` y `respuesta` incluyen las tramas completas con CRC y espacios.
`datos_hexa` contiene solamente los bytes de datos, en mayúsculas y sin espacios.
La Lily no interpreta el tipo numérico ni reordena palabras: esa conversión
corresponde a la plataforma. `date_respuesta` indica el momento de recepción de
la última respuesta válida; `date`, el armado del mensaje. Ante timeout, CRC
incorrecto, longitud incorrecta, excepción o ID no coincidente se conserva la
lectura válida anterior. Sin lectura válida previa, respuesta, datos y fecha
se publican vacíos. Una lectura válida recibida sin fecha de reloj admisible
(2024-2099) se guarda con `date_respuesta` vacía, sin completarla retroactivamente.

El límite offline en Flash SPIFFS coincide con el buffer MQTT (**2047 bytes** de contenido por mensaje, `MAX_PACKET_SIZE = 2048`), con vaciado por lotes no bloqueante al reconectar y limpieza previa de RX antes de cada transmisión Modbus RTU.

### 5.3 Payload de Diagnóstico (Keep-Alive)
Emitido periódicamente según el intervalo configurado en Flash con `DVL+SKA=<seg>` / `DVL+QKA` (**900 segundos** por defecto), con información técnica del módem y estado de la red celular:
```json
{
  "topic": "DVL/LILY-GO/OBU_123",
  "status": "keep-alive",
  "date": "2026-06-04 16:04:00",
  "latitud": "-34.6037",
  "longitud": "-58.3816",
  "Tension_principal": 5.08,
  "Tension_backup": 4.208701,
  "Version": "V07.23.00",
  "reboot_count": 12,
  "conn_type": "GPRS",
  "conn_detail": "SIM7000 LTE-M",
  "IMEI": "864273040000000",
  "IMSI": "722310100000000",
  "ICCID": "8954012200000000000",
  "RSRQ": "-11.0",
  "RSRP": "-95.0",
  "RSSI": "-78.0"
}
```

Solo en el JSON keep alive se incluyen `Tension_principal` (`GPIO36/SOLAR_IN`), `Tension_backup` y `Version`. Si `Tension_principal` supera `4.5 V`, `leer_tension_backup()` devuelve `4.208701 V` de forma unificada tanto para `keep-alive` como para `VBACK` del Motor de Eventos y `DVL+EVT_STATUS`, porque en esa condición no puede medirse la pila por `GPIO35/VVBAT`; de lo contrario se usa la lectura real de `GPIO35`. Los JSON `DS18B20`, `SERIAL`, `MODBUS`, `BLE` y `/ADC` omiten tensiones y versión. Los paquetes ya guardados conservan el valor que tenían al generarse.

### 5.4 Payload de Eventos (Micro-PLC)
Transmitido de inmediato al cumplirse la condición y temporizador TON de alguna regla (`EV0..EV3`) bajo el tópico `DVL/LILY-GO/<ID_LILY>/EVENTOS` (o encolado en Flash SPIFFS si no hay conexión MQTT):
```json
{
  "ident": "OBU_123",
  "status": "event-triggered",
  "event_id": 0,
  "date": "2026-11-20 14:30:05",
  "src": "BLE_TEMP:D47DA699A56B",
  "ble_mac": "D47DA699A56B",
  "val": 29.4,
  "op": ">",
  "threshold": 28.0,
  "ton": 10,
  "action": "MQTT"
}
```

## 6. Topología en Estrella y Gateway Local (AP Bridge)

Para escenarios industriales o de campo donde se despliegan múltiples estaciones de telemetría localmente y solo un dispositivo dispone de conectividad celular al exterior, el firmware de la LILY-GO implementa un modo Gateway local basado en una topología en estrella:

```mermaid
graph TD
    subgraph Estaciones Clientes NodeMCU
        N1[NodeMCU 1 - Sensores y Modbus]
        N2[NodeMCU 2 - ADC]
        N3[NodeMCU 3 - BLE Moko]
    end

    subgraph Puerta de Enlace LILY-GO Central Bridge
        AP[WiFi SoftAP Oculto LILYGO_BRIDGE_NET]
        Srv[Servidor HTTP Puerto 8080 retransmit]
        Core[Procesamiento y Buffer Flash]
        Modem[Modem GPRS SIM7000]
    end

    subgraph Nube
        Broker[Broker MQTT Centralizado]
    end

    N1 -->|HTTP POST JSON WiFi| AP
    N2 -->|HTTP POST JSON WiFi| AP
    N3 -->|HTTP POST JSON WiFi| AP

    AP --> Srv
    Srv --> Core
    Core -->|MQTT Publish| Modem
    Modem -->|Red Celular GPRS| Broker
```

### 6.1 Parámetros de la Red Local (AP Bridge)
Al configurar `en_wifi=2`, la LILY-GO inicializa su interfaz en modo Punto de Acceso (AP) con la siguiente configuración:
*   **SSID:** `LILYGO_BRIDGE_NET` (SSID configurado como oculto para seguridad perimetral).
*   **Contraseña (WPA2):** `TCSA-Bridge-2026`
*   **Canal WiFi:** `1`
*   **Límite de Clientes:** Máximo **10 conexiones concurrentes** administradas por hardware.
*   **Servicio Web:** Se inicializa un servidor HTTP en el puerto **8080** que expone el endpoint `/retransmit` (recibe peticiones HTTP POST).

### 6.2 Lógica de Retransmisión y Tolerancia a Fallos
1.  **Recepción y Parseo:** El servidor HTTP local recibe el JSON crudo en formato POST. Valida que el JSON sea correcto y que incluya la clave obligatoria `"topic"`.
2.  **Uplink Activo:** Si el módem celular GPRS tiene una sesión activa con el Broker MQTT central, la LILY-GO publica inmediatamente el payload recibido en el tópico correspondiente y retorna al cliente HTTP `200 OK`.
3.  **Uplink Caído (Buffer en Flash):** Si la conexión MQTT al Broker no está disponible, la LILY-GO almacena el payload en su memoria Flash NVS (usando `flash_save_packet`), previniendo la pérdida de información de las estaciones remotas. En este escenario, responde al cliente HTTP `200 SAVED_OFFLINE`.

## 7. Configuración Local (Modo AP y Web Server)

Para la puesta en marcha inicial del dispositivo o en caso de fallos de red en campo:
1.  **Activación Física:** Manteniendo presionado el botón conectado a **GPIO0 durante 5 segundos**, el microcontrolador guarda el indicador `forceAP` en Flash y se reinicia de manera segura en Modo Punto de Acceso (AP).
2.  **Red Local Generada:** Levanta un SSID visible localmente (por ejemplo, `Flash-PaPeR` o `Invitados`) y monta un Web Server privado de configuración.
3.  **Consola de Administración Web:** Ofrece endpoints HTTP interactivos para:
    *   Escanear y seleccionar redes WiFi locales.
    *   Guardar la clave del WiFi y las credenciales MQTT (IP Broker y Puerto).
    *   Actualizar parámetros de telemetría sin necesidad de recompilar el firmware.

## 8. Interfaz de Comandos de Control (CLI / MQTT)

El dispositivo responde a comandos enviados de forma directa por el puerto Serial Principal (UART0) o de forma remota a través del tópico MQTT de entrada `DVL/LILY-GO/<ID_LILY>/COMANDOS`. Las respuestas se publican en el tópico `/RESPUESTA` o por terminal.

La lista detallada de los comandos operativos, ejemplos de uso y retornos esperados se encuentra completamente documentada en el archivo de referencia técnica: [main/COMANDOS.md](main/COMANDOS.md).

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
2.  **Modo 1 (WiFi Cliente / STA):** Es el modo preferido para comunicación de bajo costo. El equipo actúa como cliente (STA) e intenta conectarse a la red WiFi configurada en NVS (vía portal AP o `DVL+SWIFI=<ssid>,<password>`, consultable con `DVL+QWIFI`). Si la asociación WiFi falla **o** si el AP sigue encendido pero falla la conexión al Broker MQTT **3 veces consecutivas** (`WIFI_MQTT_MAX_FAILS = 3`, caso "WiFi sin Internet"), apaga la asociación STA temporalmente sin borrar credenciales NVS y conmuta automáticamente al módem celular GPRS, reintentando WiFi cada 1 hora solo si hay SSID configurado.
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
*   `V08.00.00`: escaneo asíncrono de balizas BLE en ventanas de 5 segundos con pausa de 300 ms entre ventanas, intervalo de 100 ms y escucha de 40 ms (~40% de *duty cycle* para coexistencia con WiFi), `setMaxResults(64)` y sincronización `onScanEnd`/mutex (sin `stop()` concurrente en `EN_BLE=0` y con pausa automática durante FOTA WiFi).
*   Decodificación nativa de tramas propietarias del fabricante **Moko** (modelos de sensores `L02S`, `PaPeR`, `H4Pro` y `MOKO Door`).
*   En H4 Pro, el anuncio cuyo nombre contiene `DVL` o `PaPeR` (o `MK` únicamente si trae una trama válida `620A`/`EA01`/`FEAB`) queda asociado a la MAC en una caché LRU persistente de 32 dispositivos y habilita la publicación de todas sus tramas válidas (`0x40`, `0x50`, `0x60` y `0x70`). Para evitar sobreescrituras en el broker/servidor, los sensores multi-UUID resuelven el subtópico descriptivo por UUID (`DVL/LILY-GO/<ID>/BLE/<MAC>/INFO`, `/IBEACON`, `/ACCEL`, `/TH`), mientras que los mono-UUID (`EA01` y `620A`) conservan `DVL/LILY-GO/<ID>/BLE/<MAC>`.
*   La primera lectura válida tras habilitar BLE se publica inmediatamente al cerrar la primera ventana; las lecturas posteriores se publican al cumplirse `DVL+STIME` conservando en RAM la última lectura por `MAC + frameType + UUID` del período y limpiando la lista tras el envío (un período sin nuevas lecturas no repite el anterior).
*   Para cualquier parser con puerta válida (`EA01` y `MOKO Door 620A`), la primera lectura establece una referencia por MAC sin publicación inmediata (con tabla LRU de hasta 32 MACs). Las transiciones posteriores se publican de inmediato, alimentan a `MotorEventos` sin demora y evitan duplicar el envío si coinciden con el mismo tick de `STIME`. Deshabilitar BLE (`EN_BLE=0`) limpia pendientes, referencias y cachés temporales.
*   Tanto en cambios de puerta como en reportes periódicos, `date` corresponde al armado del JSON. Sin MQTT, se usa la cola Flash existente.
*   `DVL+DBG_BLE=0/1/2` y `DVL+QDBG_BLE` controlan diagnóstico persistido en NVM: `0` apagado salvo errores, `1` muestra una línea por MAC aceptada cada 15 s (priorizando la trama con `battery_mv` válido), `2` agrega BLE visibles por MAC/ventana (hasta 64 por ventana). El parser tentativo de 7 bytes queda deshabilitado.
*   Extracción dinámica de: tensión de batería de los tags en mV, temperatura, humedad relativa, estado de movimiento, aceleración en 3 ejes (X, Y, Z) e información de proximidad (UUID/Major/Minor).

### 4.3.1 Batería BLE: tensión original para cálculo en plataforma

La Lily extrae y publica `battery_mv` en EA01/LS02, FEAB/H4 (tramas
`0x40`/`0x60`/`0x70`) y Manufacturer `620A`/Door (en `620A` con cota de sanidad
`1000..15000 mV`). Se conserva el valor original del anuncio, sin curvas,
porcentajes ni compensaciones por química. La plataforma asocia cada sensor a
sus pilas y calcula el porcentaje.

El JSON BLE deja de publicar `% bat` y `battery_valid` (**cambio `MAJOR` en `V08.00.00`**) y elimina definitivamente `rawHex` (**cambio `MAJOR` en `V09.00.00`** para optimizar consumo de datos celulares). `battery_mv` se publica si es distinto de `0` y `0xFFFF`; si la trama no informa tensión se omite. H4 `0x50` no informa ni hereda batería de otras tramas.

**Integración con eventos:** `BLE_BAT` en `MotorEventos` pasa a recibir y
evaluar la tensión en **milivoltios (`mV`)** (ej. `BLE_BAT < 2500`). Cada
entrada en `bleTable` incluye un indicador `hasBat`: mientras no se reciba una
trama con `battery_mv` válido, las reglas `BLE_BAT` no se evalúan para evitar
falsas alarmas con `0`.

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
*   Evaluador determinístico de **20 reglas** (`EV0` a `EV19`, ampliado en `V09.00.00` sin modificar `partitions.csv`) ejecutado cada `100 ms` con persistencia binaria compacta en Flash NVS (`putBytes`/`getBytes`, blob de 40 B por regla con migración automática desde claves legacy `e_0_*..e_3_*`), caché BLE ampliado a **32 dispositivos** y temporizador de confirmación continua **TON** (`0` a `86400` segundos).
*   **Fuentes soportadas (`<src>`):**
    *   Alimentación y ADC: `VPRIN` (`GPIO36`), `VBACK` (`GPIO35`), `ADC0` (`GPIO34`), `ADC1` (`GPIO39`).
    *   Digitales y enlace: `DI1` (`GPIO13`), `DI2` (`GPIO14`), `COMM` (estado MQTT).
    *   Sensores cableados: `TEMP` (DS18B20) y `S0`..`S15` (expansora serial).
    *   Sensores inalámbricos BLE Moko (con filtrado opcional por dirección MAC completa o últimos 4 caracteres hex `:<mac>`): `BLE_DOOR[:<mac>]`, `BLE_MOV[:<mac>]`, `BLE_TEMP[:<mac>]`, `BLE_HUM[:<mac>]`, `BLE_BAT[:<mac>]`.
    *   Salud ESP32: `TEMP_MCU`, `HEAP`, `BTN` (`GPIO0`).
    *   Disparadores horarios (`DT0` a `DT3` configurables por `DVL+SDT=<0..3>,<fecha_hora|0>[,<tz>]`): admiten fecha puntual (`YYYY-MM-DD HH:MM:SS`), horario diario (`HH:MM:SS`), comodines (`*`) y franja horaria opcional `,<tz>` respecto a UTC (`-12`..`+14`, ej. `-3`, default `0` = UTC), manteniendo el RTC y MQTT en UTC.
*   **Acciones y rearme:** `MQTT`, `OUT:<pin>:HIGH`, `OUT:<pin>:LOW`, `OUT:<pin>:PULSE:<seg>`, `CYCLE_PWR` (`GPIO23`) y `RESTART`; con modos `ONESHOT` y `REPEAT:<seg>`. Configurables mediante `DVL+SEVT`, `DVL+QEVT` y `DVL+EVT_STATUS` (compacto, `=<id>` o `=<ini>-<fin>` para proteger el límite MQTT de `2048 B`).

### 4.7 Sincronización de Reloj UTC (`ClockSync`)
*   Módulo unificado (`ClockSync.h/.cpp`) encargado de mantener el RTC del ESP32 estrictamente en **UTC** sin depender de `+CCLK` ni zonas horarias NITZ locales del módem.
*   En modo celular (`GSM`) opera de forma **no bloqueante** con jerarquía de fuentes `RED (*PSUTTZ) < GPS < NTP (+CNTP modo 1)`. Al validar `+CNTP:` vía URC en UTC puro, aplica **backoff progresivo** ante fallos (`60 s` → `5 min` → `15 min` → `60 min`, o `60 min` directo desde el 2.º fallo si ya existe hora UTC válida por RED/GPS) y resincronización cada `8 horas` tras éxito. En modo `WiFi` opera en paralelo mediante `updateClockFromNTP_wifi()` en `Fechayhora.cpp`. En MQTT se utiliza `mqtt.setKeepAlive(120)` para minimizar tráfico celular de pings.

### 4.8 Subsistema GNSS No Bloqueante y Reintentos Programables (`V09.02.00`)
*   Máquina de estados no bloqueante en `GNSS.h/.cpp` con sondeo a **`1 Hz`**, soporte multi-constelación (`AT+CGNSMOD=1,1,1,0`: GPS + GLONASS + BeiDou) y validación de calidad del fix (`-90..90` / `-180..180`, descarta `0,0`, exige `HDOP <= 5.0` o `usat >= 4` conservando el mejor candidato dentro de la ventana).
*   **Modos `DVL+EN_GPS`:** `0` deshabilitado, `1` siempre (arranque + reintentos) y `2` inteligente (solo si no hay coordenadas válidas en NVS).
*   **Timeout y reintento automático:** `DVL+SGPS_TIME=<30..180>[,<0|300..604800>]`, `DVL+QGPS_TIME`, fix bajo demanda `DVL+GPS_FIX` y diagnóstico `DVL+QGPS`.
*   **Convivencia con red y buffering Flash:** con WiFi activo, GNSS opera en paralelo sin interrumpir MQTT; en modo celular (restricción RF del SIM7000G), cada reintento pausa limpiamente GPRS/MQTT, resguarda en **Flash SPIFFS** todos los reportes generados (incluidas alertas `/EVENTOS`) y los vacía automáticamente al reconectar.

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
  "Version": "V10.00.00",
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

### 5.4 Payload de Eventos (Micro-PLC — `V10.00.00`)
Transmitido de inmediato al cumplirse la condición y temporizador TON de alguna regla (`EV0..EV19`) bajo el tópico jerárquico **`DVL/LILY-GO/<ID_LILY>/EVENTOS/EV<id>`** (cambio `MAJOR` en `V10.00.00`; comodín `DVL/LILY-GO/+/EVENTOS/+`), o encolado en Flash SPIFFS si no hay conexión MQTT. Al volver a condición normal o deshabilitar una regla previamente disparada, publica **`"status": "event-cleared"`** en el mismo tópico (sin repetir acciones físicas):
```json
{
  "topic": "DVL/LILY-GO/OBU_123/EVENTOS/EV0",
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

### 5.5 Payload de Progreso y Estado FOTA (`V09.01.00`)
Publicado en `DVL/LILY-GO/<ID_LILY>/FOTA/STATUS` con ejecución desacoplada en `loop()`, socket celular independiente (`mux=1` en SIM7000G), validación `HTTP 200`, cierre limpio con `Update.abort()` ante fallos, reporte cada **5 %** (`0, 5, ..., 95`), `rebooting` (`100 %`) y confirmación `completed` tras el reinicio (la URL se persiste en NVS únicamente si `Update.end(true)` tiene éxito):
```json
{
  "topic": "DVL/LILY-GO/OBU_123/FOTA/STATUS",
  "ident": "OBU_123",
  "status": "downloading",
  "progress": 45,
  "date": "2026-12-29 12:30:00",
  "from_version": "V09.00.00",
  "transport": "GPRS",
  "bytes_written": 691200,
  "bytes_total": 1536000,
  "elapsed_s": 52
}
```
Estados emitidos: `started`, `downloading`, `rebooting`, `completed` (incluye `to_version`) y `error` (incluye `error_code` y `message`: `ALREADY_RUNNING`, `INVALID_URL`, `NO_NETWORK`, `HTTPS_UNSUPPORTED`, `CONNECT_FAILED`, `HEADER_TIMEOUT`, `HTTP_STATUS`, `INVALID_CONTENT_LENGTH`, `NO_SPACE`, `UPDATE_BEGIN_FAILED`, `WRITE_FAILED`, `STALL_TIMEOUT`, `DOWNLOAD_TIMEOUT`, `INCOMPLETE`, `UPDATE_END_FAILED`).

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

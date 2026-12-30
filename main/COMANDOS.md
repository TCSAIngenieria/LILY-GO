# Manual Técnico de Comandos CLI / MQTT — IoT Lite

## 1. Arquitectura de Transporte y Sintaxis General

Todos los comandos descriptos en este documento pueden ejecutarse de manera indistinta a través de cualquiera de los siguientes canales de comunicación:

1. **Interfaz Serial Local (UART0 — USB Debug):**
    * **Configuración:** `115200 bps` (`8N1`), terminador de línea `\n` o `\r\n`.
    * **Respuesta:** Impresa de forma inmediata por la misma consola serie.
2. **Broker MQTT Remoto (Tópico de Comandos):**
    * **Tópico de Suscripción (Entrada):** `DVL/LILY-GO/<ID>/COMANDOS` (ej. `DVL/LILY-GO/60000/COMANDOS`).
    * **Tópico de Publicación (Respuesta):** `DVL/LILY-GO/<ID>/RESPUESTA` (ej. `DVL/LILY-GO/60000/RESPUESTA`).
3. **Tópicos de Telemetría y Alertas Inmediatas:**
    * **Reporte de Eventos (Micro-PLC, `V10.00.00`):** `DVL/LILY-GO/<ID>/EVENTOS/EV<id>` (`EV0`..`EV19`, comodín `DVL/LILY-GO/+/EVENTOS/+`, `status`: `"event-triggered"` / `"event-cleared"`, `event_id`, `src`, `val`, `op`, `threshold`, `ton`, `action`).
    * **Progreso y Estado FOTA (`V09.01.00`):** `DVL/LILY-GO/<ID>/FOTA/STATUS` (`status`: `started`, `downloading` cada **5 %**, `rebooting`, `completed` post-reinicio y `error` con `error_code` / `message`).
4. **Retransmisión a Satélites (Modo Gateway AP Bridge / Serial Bridge):**
    * Cuando el equipo opera como Hub Central (`DVL+EN_WIFI=2` o `DVL+EN_SERIAL=2`), se suscribe a los tópicos comodín `DVL/+/+/COMANDOS` y `DVL/+/+/FOTA`, encolando y entregando automáticamente los comandos dirigidos a los nodos satélites asociados.

---

## 2. Comandos de Sistema, Identificación y FOTA

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+ID=<id>` | Define el identificador único del equipo en Flash NVM (normalizado en mayúsculas y sin espacios), actualiza el tópico raíz a `DVL/LILY-GO/<id>` y fuerza la reconexión al Broker MQTT. | `DVL+ID=60001` | `Rident_OK (TOPIC: DVL/LILY-GO/60001)` |
| `DVL+VER` | Devuelve la versión de firmware compilada actualmente en ejecución. | `DVL+VER` | `VERSION=V10.00.00` |
| `DVL+RESET` | Ejecuta un reinicio inmediato por software del microcontrolador ESP32 (`ESP.restart()`). | `DVL+RESET` | `>> Reiniciando dispositivo...` |
| `DVL+STIME=<seg>` | Configura y persiste en Flash el intervalo periódico de publicación de telemetría de sensores (entero `> 0` segundos; por defecto de fábrica **`300 s`** desde `V09.00.00`). | `DVL+STIME=300` | `TIEMPO SETEADO OK` |
| `DVL+QTIME` | Consulta el intervalo de publicación de telemetría configurado actualmente. | `DVL+QTIME` | `TIME=300` |
| `DVL+SKA=<seg>` | Configura y persiste en Flash el intervalo periódico de publicación de la trama Keep Alive (en segundos, por defecto 900s; al arrancar envía una primera trama inmediata al conectar a MQTT). | `DVL+SKA=900` | `KEEP ALIVE SETEADO OK` |
| `DVL+QKA` | Consulta el intervalo de publicación de la trama Keep Alive configurado actualmente. | `DVL+QKA` | `KEEP_ALIVE=900` |
| `DVL+FOTA=<url>` | Encola y ejecuta desde `loop()` una actualización remota de firmware (FOTA) descargando el binario desde la URL indicada (WiFi o GPRS en `mux=1` sin tumbar MQTT). Reporta inicio, progreso cada **5 %**, errores (`error_code`/`message`), `rebooting` y `completed` post-reinicio en `DVL/LILY-GO/<ID>/FOTA/STATUS`. Valida `HTTP 200`, ejecuta `Update.abort()` en todo error y solo persiste la URL en NVS tras éxito real. | `DVL+FOTA=http://servidor.com/fw/iot_lite_v090100.bin` | `FOTA_INICIADA` |
| `DVL+CFG_FOTA=<t>,<sec>` | Configura los parámetros de descarga FOTA en NVM:<br>• `<t>`: Timeout máximo en segundos (`> 0`).<br>• `<sec>`: Protocolo (`0` = HTTP estándar, `1` = HTTPS seguro). | `DVL+CFG_FOTA=600,0` | `>> FOTA CONFIGURADO: TIMEOUT=600s, SEGURIDAD=0` |
| `DVL+QCFG_FOTA` | Consulta los parámetros actuales de timeout y seguridad configurados para FOTA. | `DVL+QCFG_FOTA` | `TIMEOUT=600 \| SECURE=0` |

---

## 3. Conectividad Celular (Módem SIM7000G) y Diagnóstico Avanzado

El subsistema celular cuenta con selección inteligente de tecnología de acceso por radio (RAT), pre-configuración automática de contexto PDP (`AT+CGDCONT`), ventana de escaneo de **45 segundos** por tecnología con sondeo no bloqueante cada **3 segundos**, y niveles de diagnóstico en tiempo real.

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+EN_MODEM=<1\|0>` | Habilita (`1`) o deshabilita (`0`) el módem celular SIM7000G. Al habilitarse enciende físicamente el módem y reactiva la máquina de estados celular; al deshabilitarse fuerza operación exclusiva por WiFi. | `DVL+EN_MODEM=1` | `>> HABILITADO MODEM` |
| `DVL+QEN_MODEM` | Consulta si el módem celular se encuentra habilitado en configuración. | `DVL+QEN_MODEM` | `EN_MODEM=1` |
| `DVL+SAPN=<apn>` | Configura y almacena en memoria Flash el APN de la operadora celular. | `DVL+SAPN=igprs.claro.com.ar` | `APN SETEADO OK` |
| `DVL+QAPN` | Consulta el APN configurado actualmente en memoria no volátil. | `DVL+QAPN` | `APN=igprs.claro.com.ar` |
| `DVL+MODEM_TECH=<modo>` | Configura y persiste la política de selección de tecnología celular, aplicando el cambio en el acto:<br>• `0`: **Rotación Automática** (`LTE CAT-M1` → `LTE NB-IoT` → `2G GSM/GPRS`, 45s por ventana).<br>• `1`: **Fijo LTE CAT-M1 (eMTC)** (`AT+CNMP=38`, `AT+CMNB=1`).<br>• `2`: **Fijo LTE NB-IoT** (`AT+CNMP=38`, `AT+CMNB=2`).<br>• `3`: **Fijo 2G GSM/GPRS/EDGE** (`AT+CNMP=13`). | `DVL+MODEM_TECH=0` | `>> MODEM_TECH=0 (AUTO (CAT-M1 -> NB-IoT -> 2G))` |
| `DVL+QMODEM_TECH` | Consulta la política de tecnología configurada y la tecnología efectivamente activa en la celda actual (`+CPSI?`). | `DVL+QMODEM_TECH` | `MODEM_TECH=0 (AUTO (CAT-M1 -> NB-IoT -> 2G)) \| ACTIVA=2G (GSM/GPRS/EDGE)` |
| `DVL+DBG_MODEM=<nivel>` | Configura y persiste en NVM el nivel de verborragia de diagnóstico del módem por consola serial:<br>• `0`: **Normal / Resumido** (solo eventos principales).<br>• `1`: **Diagnóstico Detallado** (estado SIM `+CPIN`, temporizador de ventana `Xs/45s`, decodificación de registro `+CREG`/`+CGREG`/`+CEREG`, señal `+CSQ` en dBm y celda `+CPSI`).<br>• `2`: **Verborrágico Total + Raw AT** (incluye Nivel 1 + intercepción en vivo de cada comando enviado `[AT >>]` y respuesta recibida `[AT <<]` con timestamp en `ms`). | `DVL+DBG_MODEM=1` | `>> DBG_MODEM=1 (DIAGNOSTICO DETALLADO DE ESTADOS Y SENAL)` |
| `DVL+QDBG_MODEM` | Consulta el nivel de verborragia/diagnóstico del módem activo. | `DVL+QDBG_MODEM` | `DBG_MODEM=1` |
| `DVL+MODEM_STATUS` | Ejecuta una auditoría instantánea del módem devolviendo el estado físico de UART AT, tarjeta SIM, modo configurado, tecnología activa, APN, nivel de señal (`CSQ` y dBm), parámetros de radiobase (`CPSI`), estados `CREG`/`CGREG`/`CEREG`, sesión de datos GPRS y dirección IP asignada. | `DVL+MODEM_STATUS` | *(Ver bloque de ejemplo debajo)* |

### Ejemplo de salida del comando `DVL+MODEM_STATUS`

```text
========== ESTADO DETALLADO DEL MODEM ==========
Estado Fisico UART : OK (115200 bps)
Nivel Debug Modem  : 1
Modo Configurado   : AUTO (CAT-M1 -> NB-IoT -> 2G)
Tecnologia Activa  : 2G (GSM/GPRS/EDGE)
Tarjeta SIM (+CPIN): 1 (READY)
APN Configurado    : igprs.claro.com.ar
Senal (+CSQ)       : 12 (-89 dBm)
Info Celda (+CPSI) : GSM,Online,722-310,0x0c45,23059,251 CELL 850,-91,0,12-12
Registro GSM CREG  : 1 (Registrado - Red Local/Home)
Registro 2G CGREG  : 1 (Registrado - Red Local/Home)
Registro LTE CEREG : 0 (No registrado, sin buscar)
Red Celular        : CONECTADA
Sesion Datos GPRS  : ACTIVA
IP Asignada        : 10.124.88.14
================================================
```

---

## 4. Conectividad WiFi y Topología Gateway AP Bridge

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+EN_WIFI=<modo>` | Configura en caliente el modo de operación de la interfaz WiFi:<br>• `0`: **Deshabilitado** (apaga radio WiFi; el equipo transmite exclusivamente por módem celular).<br>• `1`: **Cliente Estándar (STA)** (conecta a la red WiFi configurada con fallback automático a GPRS ante caída física de WiFi **o** tras **3 fallos consecutivos** de conexión al broker MQTT por WiFi sin Internet; reintento horario si hay SSID configurado).<br>• `2`: **Gateway AP Bridge** (levanta punto de acceso oculto local para concentrar satélites NodeMCU y salir a Internet por módem celular). | `DVL+EN_WIFI=2` | `>> HABILITADO WIFI AP BRIDGE` |
| `DVL+QEN_WIFI` | Consulta el modo de operación WiFi configurado actualmente (`0`, `1` o `2`). | `DVL+QEN_WIFI` | `EN_WIFI=2` |
| `DVL+SWIFI=<ssid>,<password>` | Configura y persiste en NVS (`"wifi"`) las credenciales de la red WiFi cliente (respeta mayúsculas/minúsculas y espacios internos del SSID). Admite red abierta (`<password>` vacío, ej. `DVL+SWIFI=RedAbierta,`) y borrado (`DVL+SWIFI=,`). Valida SSID `1..32` y password vacío o `8..63` caracteres. En modo `EN_WIFI=1` se aplica en el siguiente ciclo de `loop()` para no perder el ACK MQTT. | `DVL+SWIFI=MiRed,Clave1234` | `>> WIFI CONFIGURADO: SSID=MiRed (RECONECTANDO)` |
| `DVL+QWIFI` | Consulta las credenciales WiFi guardadas (incluye contraseña visible), el modo `EN_WIFI`, el estado de asociación STA (IP y RSSI si está conectado) y el transporte activo (`WIFI`, `GPRS` o `NINGUNO`). | `DVL+QWIFI` | `WIFI_SSID=MiRed \| PASS=Clave1234 \| EN_WIFI=1 \| ESTADO=CONECTADO (IP 192.168.1.50, RSSI -62 dBm) \| ACTIVO=WIFI` |

### Parámetros Técnicos de la Red Local AP Bridge (`DVL+EN_WIFI=2`)
* **SSID:** `LILYGO_BRIDGE_NET` *(Red oculta / Hidden SSID)*
* **Seguridad / Contraseña (WPA2-PSK):** `TCSA-Bridge-2026`
* **Canal RF / Capacidad:** Canal `1` — Hasta **10 nodos satélites concurrentes**
* **Dirección IP del Gateway (IoT Lite):** `192.168.4.1` (Puerto HTTP `8080`)
* **Endpoints del Servidor Local:**
    * `POST /retransmit`: Recibe payloads JSON de los satélites, los publica en MQTT (o almacena en Flash ante corte) y responde con comandos encolados (`|CMD:<comando>`).
    * `GET /time`: Expone el epoch UTC actual para sincronización de RTC de los satélites.
    * `GET /fota_proxy`: Proxy HTTP de streaming que descarga y retransmite actualizaciones de firmware hacia los satélites a través del enlace celular.

---

## 5. Geolocalización (GNSS / Posicionamiento Manual)

Desde `V09.02.00`, el subsistema GNSS opera de forma **no bloqueante** (sondeo a `1 Hz`), habilita **multi-constelación** (`AT+CGNSMOD=1,1,1,0`: GPS + GLONASS + BeiDou), valida coordenadas (`-90..90`, `-180..180`, descarta `0,0`) y calidad del fix (`HDOP <= 5.0` o `usat >= 4`, conservando el mejor candidato dentro de la ventana). En equipos con WiFi activo, la búsqueda GNSS corre en paralelo sin demorar MQTT. En modo celular, durante los **reintentos automáticos** o `DVL+GPS_FIX`, el módem pausa temporalmente la sesión GPRS/MQTT (restricción RF del SIM7000G), **todo reporte generado se guarda en Flash SPIFFS** (incluyendo `/EVENTOS`) y se envía automáticamente al reconectar.

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+EN_GPS=<0\|1\|2>` | Configura el modo GNSS en NVM:<br>• `0`: **Deshabilitado** (coordenadas manuales).<br>• `1`: **Siempre** (busca al arranque y en reintentos programados).<br>• `2`: **Inteligente** (solo busca si no hay coordenadas válidas guardadas en Flash). | `DVL+EN_GPS=2` | `>> HABILITADO GPS (SOLO SIN COORDENADAS VALIDAS)` |
| `DVL+QEN_GPS` | Consulta el modo GNSS configurado (`0`, `1` o `2`). | `DVL+QEN_GPS` | `EN_GPS=2` |
| `DVL+SGPS_TIME=<seg>[,<reintento>]` | Configura en NVM la ventana de búsqueda (`30..180` s, default `60`) y, opcionalmente, el intervalo de **reintento automático** (`0` = deshabilitado, o `300..604800` s). | `DVL+SGPS_TIME=90,3600` | `>> GPS_TIME SETEADO: TIMEOUT=90s, REINTENTO=3600s` |
| `DVL+QGPS_TIME` | Consulta la ventana de búsqueda y el intervalo de reintento GNSS configurados. | `DVL+QGPS_TIME` | `GPS_TIMEOUT=90s \| GPS_RETRY=3600s` |
| `DVL+GPS_FIX` | Dispara una búsqueda GNSS bajo demanda (en GPRS pausa datos brevemente, resguarda reportes en Flash y reconecta al finalizar). | `DVL+GPS_FIX` | `>> GPS_FIX INICIADO (TIMEOUT=90s)` |
| `DVL+QGPS` | Devuelve diagnóstico completo GNSS: modo, estado (`IDLE`/`BUSCANDO`/`COOLDOWN`), último resultado, origen (`GPS`/`MANUAL`/`N/A`), `LAT`/`LON`, satélites `usat/vsat`, `HDOP`, timeout, reintento y tiempo restante al próximo reintento. | `DVL+QGPS` | `EN_GPS=1 \| ESTADO=IDLE \| ULTIMO=FIX_OK \| ORIGEN=GPS \| ...` |
| `DVL+SLAT=<lat>` | Define manualmente la latitud (`-90.0` a `90.0`), valida el formato y marca origen `MANUAL` en Flash. | `DVL+SLAT=-34.603722` | `RLAT_OK` |
| `DVL+QLAT` | Consulta la última latitud válida almacenada (manual o adquirida por GNSS). | `DVL+QLAT` | `LAT=-34.603722` |
| `DVL+SLONG=<long>` | Define manualmente la longitud (`-180.0` a `180.0`), valida el formato y marca origen `MANUAL` en Flash. | `DVL+SLONG=-58.381592` | `RLONG_OK` |
| `DVL+QLONG` | Consulta la última longitud válida almacenada (manual o adquirida por GNSS). | `DVL+QLONG` | `LONG=-58.381592` |

---

## 6. Sensores, Escáner BLE, Puerto Serial Secundario y Expansora

Desde `V08.00.00`, BLE escanea en ventanas asíncronas de 5 s con pausa de 300 ms entre ventanas, intervalo de radio de 100 ms y escucha de 40 ms (~40% de *duty cycle*) para convivir con WiFi, filtro de duplicados, `setMaxResults(64)` y sincronización `onScanEnd`/mutex (pausando automáticamente durante FOTA por WiFi). Al deshabilitar (`EN_BLE=0`), la ventana en curso cierra de forma segura sin `stop()` concurrente.

La primera lectura válida obtenida tras habilitar BLE se publica inmediatamente al cerrar la primera ventana; las lecturas siguientes se publican por `DVL+STIME` conservando la última disponible por MAC/tipo/UUID del período y limpiando la lista tras el envío (sin repetir períodos sin nuevas lecturas). En H4 Pro se mantienen las cuatro tramas `0x40`/`0x50`/`0x60`/`0x70`, la caché LRU de 32 nombres y los subtópicos `INFO`/`IBEACON`/`ACCEL`/`TH`. El filtro por nombre `MK` solo ingresa en caché si la trama es válida (`620A`, `EA01` o `FEAB`).

EA01 y MOKO Door `620A` conservan `door` y `door_open`. La primera lectura válida por MAC establece referencia; luego publican por cambio de estado (alimentando `MotorEventos` al instante y evitando duplicar el mismo dato si coincide con el tick de `STIME`) y por `STIME`. Se conserva únicamente el último cambio pendiente por MAC/tipo/UUID hasta su procesamiento. Al deshabilitar BLE se limpian pendientes y referencias.

En todos los reportes BLE, `date` es la hora de armado del JSON. Con MQTT desconectado se guarda el JSON en Flash mediante la ruta existente. El motor de eventos recibe `battery_mv` (en **mV**, protegida ante ausencia de dato en tramas como `0x50`) al cerrar el escaneo y en transiciones de puerta.

**Batería BLE (`V08.00.00`) y payload compacto (`V09.00.00`):** la Lily publica únicamente `battery_mv` con los mV originales del anuncio (en `620A` con rango de sanidad `1000..15000 mV`). El cálculo de porcentaje y la selección de química/pilas se realizan en la plataforma. Se retiraron los campos JSON `% bat` y `battery_valid` (`V08.00.00`) y **`rawHex` fue eliminado definitivamente** en `V09.00.00` para reducir consumo de datos celulares, omitiéndose `battery_mv` cuando vale `0` o `0xFFFF` (H4 `0x50` no hereda batería).

La fuente `BLE_BAT` en `MotorEventos` evalúa **milivoltios (`mV`)** (ej. `< 2500`). Si un sensor aún no reportó una trama con `battery_mv` válido (`hasBat == false`), la regla no se evalúa para evitar falsas alarmas con `0`. Ver [Batería BLE](../PRD.md#431-batería-ble-tensión-original-para-cálculo-en-plataforma).

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+EN_SENSOR=<1\|0>` | Habilita (`1`) o deshabilita (`0`) la lectura periódica del sensor de temperatura OneWire (`DS18B20`), publicado bajo el subtópico `/DS18B20`. | `DVL+EN_SENSOR=1` | `>> HABILITADO LECTURA SENSOR` |
| `DVL+QEN_SENSOR` | Consulta el estado de habilitación del sensor DS18B20. | `DVL+QEN_SENSOR` | `EN_SENSOR=1` |
| `DVL+EN_BLE=<1\|0>` | Habilita (`1`) o deshabilita (`0`) el escaneo BLE asíncrono para sensores **MOKO** (nombre que contiene `DVL`, `PaPeR` o `MK`; caché LRU de 32 MACs). Convive simultáneamente con `EN_SENSOR`, `EN_SERIAL` y `EN_MODBUS`. Publica en `/BLE/<MAC>` (mono-UUID `EA01`/`620A`) y en `/BLE/<MAC>/<INFO\|IBEACON\|ACCEL\|TH>` para sensores multi-UUID H4 Pro (`0x40`/`0x50`/`0x60`/`0x70`). | `DVL+EN_BLE=1` | `>> HABILITADO BLE` |
| `DVL+QEN_BLE` | Consulta si el escáner BLE se encuentra activo. | `DVL+QEN_BLE` | `EN_BLE=1` |
| `DVL+DBG_BLE=<0\|1\|2>` | Guarda en NVM el diagnóstico BLE: 0 apagado salvo errores; 1 una línea por MAC aceptada de una ventana cada 15 s (nombre, servicio, RSSI y mV si disponibles); 2 agrega visibles por MAC/ventana de 5 s sin tope de MAC. No altera el filtro ni MQTT. | `DVL+DBG_BLE=1` | `>> DBG_BLE=1` |
| `DVL+QDBG_BLE` | Consulta el nivel de diagnóstico BLE activo. | `DVL+QDBG_BLE` | `DBG_BLE=1` |
| `DVL+EN_SERIAL=<modo>` | Configura el modo del puerto serie secundario `UART2` (`RX=GPIO32`, `TX=GPIO33`). Al activarse (`1` o `2`), deshabilita `EN_MODBUS` por exclusión mutua:<br>• `0`: Deshabilitado.<br>• `1`: Lectura de placa expansora (`S0..S15`), publicada en `/SERIAL`.<br>• `2`: **Bridge Serial Bidireccional** (recibe JSONs de un nodo satélite por UART2, los retransmite a MQTT y devuelve hora epoch + comandos pendientes). | `DVL+EN_SERIAL=1` | `>> HABILITADO LECTURA SERIAL (EN_MODBUS=0)` |
| `DVL+QEN_SERIAL` | Consulta el modo configurado en el puerto serial secundario (`0`, `1` o `2`). | `DVL+QEN_SERIAL` | `EN_SERIAL=1` |
| `DVL+SBAUD=<baud>` | Configura en tiempo real y persiste en NVM la velocidad de `UART2`. Valores admitidos: `1200`, `2400`, `4800`, `9600`, `19200`, `38400`, `57600`, `115200`. | `DVL+SBAUD=9600` | `>> BAUD RATE SETEADO A 9600` |
| `DVL+QBAUD` | Consulta el baud rate actual configurado para `UART2`. | `DVL+QBAUD` | `BAUD=9600` |
| `DVL+SFINI=<texto>` | Configura la cadena marcadora de inicio de trama para el parser serial en modo `1`. | `DVL+SFINI=DATA,` | `[OK] StartMarker: DATA,` |
| `DVL+QFINI` | Consulta el marcador de inicio de trama configurado. | `DVL+QFINI` | `START_MARKER=DATA,` |
| `DVL+SFFIN=<texto>` | Configura la cadena marcadora de fin de trama para el parser serial en modo `1`. | `DVL+SFFIN=\r` | `[OK] EndMarker: \r` |
| `DVL+QFFIN` | Consulta el marcador de fin de trama configurado. | `DVL+QFFIN` | `END_MARKER=\r` |
| `DVL+SPARSE=<char>` | Configura el carácter delimitador de campos del parser serial. | `DVL+SPARSE=,` | `[OK] Separador: ,` |
| `DVL+QPARSE` | Consulta el carácter separador del parser serial. | `DVL+QPARSE` | `SEPARATOR=,` |
| `DVL+EXP_RESET` | Realiza un ciclo de potencia física (apaga durante 1s y vuelve a energizar `SENSOR_POWER_PIN`) sobre la placa expansora externa. | `DVL+EXP_RESET` | `>> Reiniciando expansora...` |
| `EXP+<comando>` | Reenvía en forma transparente la instrucción `EXP+<comando>` por `UART2` hacia la placa expansora y aguarda hasta 5 segundos su respuesta. | `EXP+STATUS` | `RESP_EXPANSORA: OK` |

---

## 7. Maestro Modbus RTU (Sobre UART2)

| Comando | Descripción | Ejemplo | Respuesta |
|:---|:---|:---|:---|
| `DVL+EN_MODBUS=<1\|0>` | Habilita o deshabilita Modbus en UART2. Al habilitarlo, desactiva `EN_SERIAL`. | `DVL+EN_MODBUS=1` | `>> HABILITADO MODBUS (EN_SERIAL=0)` |
| `DVL+QEN_MODBUS` | Consulta si Modbus está habilitado. | `DVL+QEN_MODBUS` | `EN_MODBUS=1` |
| `DVL+SPARITY_MODBUS=<NONE\|EVEN\|ODD>` | Configura y guarda la paridad de Modbus. El valor inicial es `NONE`; si Modbus está inactivo se aplica al habilitarlo. | `DVL+SPARITY_MODBUS=EVEN` | `PARITY_MODBUS=EVEN` |
| `DVL+QPARITY_MODBUS` | Consulta la paridad guardada para Modbus, incluso si está deshabilitado. | `DVL+QPARITY_MODBUS` | `PARITY_MODBUS=EVEN` |
| `DVL+MODBUS=<idx>,<id>,<func>,<addr>,<qty>` | Guarda una consulta en una de las 25 ranuras (`idx` 1-25). Admite números decimales o `0x` hexadecimales. | `DVL+MODBUS=25,3,3,0,1` | `[OK] MODBUS#25 ID=0x3 FUNC=0x3 ADDR=0x0 QTY=0x1` |
| `DVL+MODBUSCLR=<idx\|ALL>` | Borra una ranura o todas. | `DVL+MODBUSCLR=ALL` | `[OK] Todas las tramas Modbus borradas` |
| `DVL+QMODBUS` | Devuelve las consultas configuradas. | `DVL+QMODBUS` | `[OK] MODBUS#1 ID=0x03 FUNC=0x03 ADDR=0x0000 QTY=0x0001` |

`idx` identifica la consulta (1-25 mediante comando) y determina el tópico MQTT: `DVL/LILY-GO/<ID_EQUIPO>/MODBUS/<idx>`. Cada consulta genera un mensaje independiente, aunque varias consulten al mismo dispositivo Modbus. El ID del dispositivo es el primer byte de `consulta`; no determina el sufijo del tópico. Esto cambia el significado del tópico respecto del formato anterior por dispositivo.

Configurar o borrar una ranura requiere un `idx` entero válido entre 1 y `MODBUS_MAX_FRAMES` (25). Valores vacíos, fuera de rango o con texto sobrante se rechazan antes de convertirlos a 8 bits; por ejemplo, 257 no modifica la ranura 1. Para borrar todas las consultas se usa exclusivamente `DVL+MODBUSCLR=ALL`; `0` no equivale a `ALL`. Con 25 consultas activas, cada una se repite aproximadamente cada 50 segundos o más según las demás tareas. Se publican 25 mensajes por intervalo, conservando el límite individual offline existente.

Los campos numéricos usan base automática: escribir los decimales sin ceros iniciales, o usar el prefijo `0x` para hexadecimal. Por ejemplo, ocho se escribe `8` o `0x08`; `08` no es válido porque un cero inicial selecciona base octal.

La velocidad de UART2 se configura con `DVL+SBAUD` y se comparte con serial; cambiarla no modifica la paridad Modbus guardada. Modbus usa 8 bits de datos y 1 bit de parada: `NONE` es 8N1, `EVEN` es 8E1 y `ODD` es 8O1. Al habilitar serial se usa 8N1 y al volver a Modbus se aplica su paridad guardada.

El valor inicial de paridad es `NONE` cuando no existe uno guardado. Se aceptan mayúsculas y minúsculas; la consulta siempre devuelve `NONE`, `EVEN` u `ODD`. Un valor inválido devuelve `ERROR: Paridad invalida (NONE, EVEN, ODD)` sin modificar la configuración. Si serial está activo, el comando guarda la paridad Modbus pero serial continúa en 8N1. Tras reiniciar, se recuperan el baud y la paridad guardados y se aplica el formato del modo habilitado.

Modbus consulta los idx configurados de manera continua y publica únicamente al cumplirse `DVL+STIME`. El reporte de cada idx contiene su última respuesta válida. Si MQTT está conectado se publica directamente; sin conexión se guarda en flash. La descarga del histórico permanece igual y puede pausar temporalmente las consultas Modbus.

Ejemplo para 4800 baud, paridad EVEN, 8 bits de datos y 1 bit de parada:

```text
DVL+SBAUD=4800
DVL+SPARITY_MODBUS=EVEN
DVL+MODBUS=1,1,3,36,2
DVL+EN_MODBUS=1
DVL+QBAUD
DVL+QPARITY_MODBUS
DVL+QEN_MODBUS
DVL+QMODBUS
```

Las consultas de estado deben mostrar `BAUD=4800`, `PARITY_MODBUS=EVEN` y `EN_MODBUS=1`. Para seleccionar las otras paridades se utiliza `DVL+SPARITY_MODBUS=NONE` o `DVL+SPARITY_MODBUS=ODD`. No se configuran bits de datos o parada mediante estos comandos.

Cuando se cambia y guarda un valor diferente de baud o paridad se limpian las últimas respuestas Modbus de la RAM, incluso si Modbus está deshabilitado. Las consultas configuradas y los mensajes guardados en flash se conservan. Hasta la próxima lectura, los campos de respuesta pueden estar vacíos. Una consulta de estado, un valor inválido o volver a configurar el mismo valor no los limpia.

Cada mensaje MQTT Modbus incluye `baud` (número), `paridad` (`NONE`, `EVEN` u `ODD`), `consulta` (trama TX completa con CRC), `respuesta` (última trama RX válida con CRC), `datos_hexa` (bytes de datos sin espacios ni cabecera ni CRC) y `date_respuesta` (UTC del reloj al recibir esa respuesta). `date` conserva el momento de armado del mensaje. Los datos mantienen el orden de bytes recibido; la conversión específica de cada sensor corresponde al receptor. Se retiran las claves dinámicas `addr...`.

Solo se actualizan respuesta, datos y fecha al validar ID, función, longitud y CRC. Para funciones 05/06 también se verifica el eco de dirección y valor. Ante timeout, trama inválida o excepción se conserva la última lectura válida de esa consulta. Antes de la primera lectura válida, `respuesta`, `datos_hexa` y `date_respuesta` están vacíos. Si al recibir un dato válido el reloj no tiene un año admisible (2024-2099), se guarda el dato con fecha vacía y no se le asigna una fecha después. Las lecturas y sus fechas están en RAM: se limpian al reiniciar, al reconfigurar o borrar la consulta y al cambiar baud o paridad; no se borran los paquetes históricos ya guardados.

Una respuesta válida actualiza `respuesta`, `datos_hexa` y `date_respuesta` en RAM, aunque el dato sea igual al anterior. Las respuestas fallidas conservan la última válida. Al cumplirse `DVL+STIME` se publica un JSON por cada idx configurado con el último dato disponible; los cambios entre reportes no se publican individualmente. El keep-alive usa `DVL+SKA` de forma independiente.

El timeout RX sigue en 200 ms (con vaciado previo de bytes residuales antes de transmitir y buffer de 256 bytes, validando `qty` 1..125 para funciones `03`/`04` y 1..2000 para `01`/`02`) y el polling en una consulta cada 2 s como mínimo. El guardado offline en Flash SPIFFS admite hasta **2047 bytes** de contenido por mensaje (`MAX_PACKET_SIZE = 2048`), en paridad con el buffer MQTT, con vaciado por lotes no bloqueante al reconectar. Los mensajes históricos ya encolados conservan su formato y tópico anteriores.

---

## 8. Conversor Analógico-Digital (ADC) y Monitoreo de Alimentación

### Asignación de Pines Analógicos (ESP32 ADC1 — 12 bits, Atenuación 11 dB)
* **`GPIO36` (`S_VP / SOLAR_IN`) — Alimentación Principal (`Tension_principal`):** Muestreo automático con promedio de 8 lecturas (`analogReadMilliVolts`) y compensación de divisor resistivo (`x2.0`). Se publica solo en el JSON de `keep-alive`. Este pin mide `SOLAR_IN`, no `VIN_5V`.
* **`GPIO35` (`IO35 / VVBAT`) — Alimentación de Backup / Batería (`Tension_backup`):** Muestreo automático con promedio de 8 lecturas (`analogReadMilliVolts`) y compensación de divisor resistivo (`x2.0`). Cuando `Tension_principal > 4.5 V`, `leer_tension_backup()` devuelve `4.208701 V` de forma unificada tanto para el JSON `keep-alive` como para la regla `VBACK` del motor de eventos y `DVL+EVT_STATUS`; en caso contrario utiliza la lectura real de `GPIO35`. Los JSON `DS18B20`, `SERIAL`, `MODBUS`, `BLE` y `/ADC` no incluyen estas tensiones.
* **`GPIO34` — Entrada Analógica Externa `ADC0` (Índice `<n> = 0`):** Canal analógico configurable con filtro de umbral mínimo, promedio móvil (`cantMed`) y calibración lineal (`factor` / `offset`). Publicado bajo la clave `"adc0"` en el subtópico `/ADC`.
* **`GPIO39` (`S_VN`) — Entrada Analógica Externa `ADC1` (Índice `<n> = 1`):** Canal analógico configurable con filtro de umbral mínimo, promedio móvil (`cantMed`) y calibración lineal (`factor` / `offset`). Publicado bajo la clave `"adc1"` en el subtópico `/ADC`.

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+EN_ADC=<1\|0>` | Habilita (`1`) o deshabilita (`0`) la publicación periódica independiente de **`ADC0` (`GPIO34`)** y **`ADC1` (`GPIO39`)** en el subtópico `/ADC`. | `DVL+EN_ADC=1` | `>> HABILITADO REPORTE ADC INDEPENDIENTE` |
| `DVL+QEN_ADC` | Consulta si el reporte independiente `/ADC` se encuentra habilitado. | `DVL+QEN_ADC` | `EN_ADC=1` |
| `DVL+SFIL=<n>,<m>,<p>` | Configura los parámetros de umbral/filtro para el canal ADC `<n>` (**`0` = `GPIO34 / ADC0`**, **`1` = `GPIO39 / ADC1`**), persistidos en `adc_config`:<br>• `<m>`: Umbral mínimo tolerable (si la lectura es `<= m`, se reemplaza por `<p>`).<br>• `<p>`: Valor de reemplazo asignado. | `DVL+SFIL=0,0.5,10.0` | `FILTRO SETEADO OK` |
| `DVL+QFIL` | Consulta los coeficientes de filtro configurados para ambos canales ADC (**`FIL0` = `GPIO34`**, **`FIL1` = `GPIO39`**). | `DVL+QFIL` | `FIL0=0.50,10.00 \| FIL1=0.00,0.00` |
| `DVL+SFACTOR=<n>,<m>,<p>` | Configura el factor de escala lineal (`m`, ganancia) y desplazamiento (`p`, offset) para calibrar el canal ADC `<n>` (**`0` = `GPIO34 / ADC0`**, **`1` = `GPIO39 / ADC1`**): `Valor = (Lectura * m) + p`. | `DVL+SFACTOR=0,1.0,0.0` | `FACTOR SETEADO OK` |
| `DVL+QFACTOR` | Consulta los factores de ganancia y offset de ambos canales ADC (**`FAC0` = `GPIO34`**, **`FAC1` = `GPIO39`**). | `DVL+QFACTOR` | `FAC0=1.00,0.00 \| FAC1=1.00,0.00` |
| `DVL+SALI=<muestras>` | Define la cantidad de muestras utilizadas para el filtro de alisado (promedio móvil) de las entradas `GPIO34` (`ADC0`) y `GPIO39` (`ADC1`) (`> 0`, por defecto `50`). | `DVL+SALI=50` | `ALISADO SETEADO OK` |
| `DVL+QALI` | Consulta la cantidad de muestras de alisado configurada actualmente. | `DVL+QALI` | `ALISADO=50` |
| `DVL+STADC=<ciclos>` | Define el período de muestreo de `GPIO34` y `GPIO39` en múltiplos de `100 ms` (rango válido: `1` a `65000`, ej. `10` = `1000 ms`). | `DVL+STADC=10` | `TIME ADC SETEADO OK` |
| `DVL+QTADC` | Consulta el divisor de tiempo de muestreo ADC configurado. | `DVL+QTADC` | `TIME ADC=10` |

---

## 9. Motor de Eventos Programable (Micro-PLC)

El equipo dispone de un motor interno de **20 reglas determinísticas** (`EV0` a `EV19`, ampliado en `V09.00.00` con almacenamiento compacto binario en NVS y migración automática desde `V08.xx`), evaluadas cada 100 ms en segundo plano. Cada regla implementa un bloque de control tipo PLC con temporizador de confirmación continua (**TON - Timer On-Delay**), accionamiento de hardware y emisión inmediata de alertas MQTT en el subtópico jerárquico **`DVL/LILY-GO/<id>/EVENTOS/EV<n>`** (`V10.00.00`: `"event-triggered"` al disparar y `"event-cleared"` al volver a condición normal o al deshabilitar una regla disparada).

### Formato de Configuración (`DVL+SEVT`)
```text
DVL+SEVT=<id>,<en>,<fuente>,<operador>,<umbral>,<ton_seg>,<accion>,<modo>
```
* **`<id>`:** Identificador de la regla (`0` a `19`).
* **`<en>`:** Habilitación (`1` = Activa, `0` = Inactiva). Para borrar/apagar una regla basta con `DVL+SEVT=<id>,0`.
* **`<fuente>`:** Variable monitoreada por la regla:
  * **Alimentación y Analógicos:**
    * `VPRIN`: Tensión de alimentación principal (`GPIO36 / SOLAR_IN`, en Voltios).
    * `VBACK`: Tensión de batería / backup (`GPIO35 / VVBAT`, en Voltios).
    * `ADC0`: Canal analógico general 0 (`GPIO34`, en Voltios).
    * `ADC1`: Canal analógico general 1 (`GPIO39`, en Voltios).
  * **Entradas Digitales y Conectividad:**
    * `DI1`: Entrada digital 1 (`GPIO13`, `1` = abierto/HIGH por pull-up, `0` = cerrado a masa).
    * `DI2`: Entrada digital 2 (`GPIO14`, `1` = abierto/HIGH por pull-up, `0` = cerrado a masa).
    * `COMM`: Estado de conexión al Broker MQTT (`1` = conectado, `0` = desconectado).
  * **Sensores Físicos e Industriales Cableados:**
    * `TEMP`: Temperatura del sensor OneWire DS18B20 (en °C).
    * `S0` a `S15`: Canales de entrada de la placa expansora serial (lecturas de sensores de campo).
  * **Sensores Inalámbricos BLE (MOKO):**
    * `BLE_DOOR[:<mac>]`: Sensor magnético de apertura (`1` = abierto, `0` = cerrado).
    * `BLE_MOV[:<mac>]`: Sensor PIR / Movimiento (`1` = movimiento detectado, `0` = reposo).
    * `BLE_TEMP[:<mac>]`: Temperatura ambiental transmitida por baliza BLE (en °C).
    * `BLE_HUM[:<mac>]`: Humedad relativa ambiental BLE (en % HR).
    * `BLE_BAT[:<mac>]`: Tensión de batería de la baliza BLE en **milivoltios (`mV`)** (desde `V08.00.00`, ej. `< 2500`; no se evalúa hasta recibir una trama con `battery_mv` válido). La plataforma calcula el porcentaje a partir de `battery_mv`.
    > **Identificación de Sensor BLE (`:<mac>`):** En instalaciones con múltiples balizas BLE recibidas simultáneamente, se puede especificar la dirección MAC del sensor deseado separada por dos puntos (ej. `BLE_TEMP:D47DA699A56B` o usando los últimos 4 caracteres `BLE_TEMP:A56B`). Si se omite la MAC (ej. `BLE_TEMP`), la regla evaluará la última baliza recibida en el sistema (modo genérico).
  * **Salud y Diagnóstico del Hardware (ESP32):**
    * `TEMP_MCU`: Temperatura interna del silicio ESP32 (en °C, vía sensor integrado).
    * `HEAP`: Memoria RAM libre del sistema (en bytes, monitoreo de fuga de memoria).
    * `BTN`: Pulsador físico local en placa `IO0` (`0` = presionado, `1` = suelto por pull-up).
  * **Disparadores Programables por Fecha y Hora (4 índices):**
    * `DT0` a `DT3` (alias aceptados: `TIME0`..`TIME3`, `DATE0`..`DATE3`): Variables horarias configurables mediante el comando `DVL+SDT=<0..3>,<fecha_hora>[,<tz>]`. Valen `1` cuando el reloj interno sincronizado del equipo (UTC, desplazado a la franja `<tz>` configurada) coincide con la programación del índice correspondiente, y `0` fuera de ese horario.
    > **Formatos admitidos en `DVL+SDT`:**<br>• **Fecha y hora puntual:** `YYYY-MM-DD HH:MM:SS` o `YYYY-MM-DD HH:MM` (ej. `2026-11-20 14:30:00`).<br>• **Horario diario recurrente:** `HH:MM:SS` o `HH:MM` (ej. `08:00:00`, equivale a `*-*-* 08:00:00`).<br>• **Comodines por campo (`*`):** Se admite `*` en cualquier campo `YYYY`, `MM`, `DD`, `HH`, `MM`, `SS` (ej. `*-*-01 12:00:00` para el día 1 de cada mes a las 12:00 hs).<br>• **Franja horaria opcional (`[,<tz>]`):** Offset respecto a UTC al final separado por coma (rango `-12` a `+14`; admite enteros como `-3`, `+2`, `0`, o `HH:MM` como `-3:30`, o prefijo `UTC-3`). Si se omite, evalúa en **UTC (`0`)**. El RTC interno y los reportes MQTT continúan estrictamente en UTC.<br>• **Deshabilitar índice:** `DVL+SDT=<0..3>,0` o `OFF`.
* **`<operador>`:** Comparación matemática: `>`, `<`, `>=`, `<=`, `==`, `!=`.
* **`<umbral>`:** Valor numérico de comparación (ej. `11.5`, `2.80`, `1`, `0`).
* **`<ton_seg>`:** Temporizador TON en segundos (`0` a `86400`). Tiempo continuo que la condición debe cumplirse para validar el disparo (filtra transitorios y ruidos).
* **`<accion>`:** Comportamiento ante el disparo:
  * `MQTT`: Publicación exclusiva de alerta JSON en `DVL/LILY-GO/<id>/EVENTOS/EV<n>` (si no hay red, guarda en Flash SPIFFS). Al normalizarse (o deshabilitar una regla previamente disparada) emite `"status": "event-cleared"` en el mismo tópico.
  * `OUT:<pin>:HIGH`: Activa y enclava en nivel alto el pin GPIO especificado (ej. `OUT:15:HIGH`).
  * `OUT:<pin>:LOW`: Desactiva el pin GPIO especificado (ej. `OUT:15:LOW`).
  * `OUT:<pin>:PULSE:<seg>`: Emite un pulso activo temporizado en el pin indicado y lo apaga automáticamente al vencer (ej. `OUT:15:PULSE:30`).
  * `CYCLE_PWR`: Cicla por 1 segundo la energía de sensores/expansora en `SENSOR_POWER_PIN` (`GPIO23`).
  * `RESTART`: Publica la alerta y reinicia el microcontrolador.
* **`<modo>`:** Política de rearme:
  * `ONESHOT`: Dispara una única vez; no vuelve a alertar hasta que la variable retorne a valores normales.
  * `REPEAT:<seg>`: Si la condición anormal persiste, retransmite la alerta periódicamente cada `<seg>` segundos (ej. `REPEAT:300`).

| Comando | Parámetros y Descripción Técnica | Ejemplo de Envío | Respuesta Esperada |
|:---|:---|:---|:---|
| `DVL+SEVT=<id>,<en>,<src>,<op>,<th>,<ton>,<act>,<trg>` | Programa y persiste en Flash NVS (formato binario compacto) una de las 20 reglas del motor de eventos (`0` a `19`, o `DVL+SEVT=<id>,0` para deshabilitar). | `DVL+SEVT=0,1,VPRIN,<,11.5,30,MQTT,ONESHOT` | `>> EVENTO EV0 CONFIGURADO OK` |
| `DVL+QEVT=<id>` | Consulta la configuración completa de la regla `<id>` (`0` a `19`). | `DVL+QEVT=0` | `EV0=1,VPRIN,<,11.50,30,MQTT,ONESHOT` |
| `DVL+SDT=<id>,<fecha_hora\|0>[,<tz>]` | Configura y persiste en Flash NVM el disparador de fecha y hora `<id>` (`0` a `3`), aceptando fecha completa (`YYYY-MM-DD HH:MM:SS`), hora diaria (`HH:MM:SS`), comodines (`*`), franja horaria opcional `,<tz>` (`-12`..`+14`, default `0` = UTC) o `0` para desactivar. | `DVL+SDT=0,09:00:00,-3`<br>`DVL+SDT=1,2026-11-20 08:30:00` | `>> DISPARADOR DT0 CONFIGURADO OK (DT0=*-*-* 09:00:00 (UTC-3, ESTADO=0))` |
| `DVL+QDT=<id>` | Consulta la programación, franja horaria y estado actual (`0` o `1`) del disparador horario `<id>` (`0` a `3`). | `DVL+QDT=0` | `DT0=*-*-* 09:00:00 (UTC-3, ESTADO=0)` |
| `DVL+QDT` | Lista la hora actual del reloj interno (`RTC` en UTC) y la programación de los 4 índices (`DT0` a `DT3`). | `DVL+QDT` | `RTC=2026-11-18 14:00:00 UTC`<br>`DT0=*-*-* 09:00:00 (UTC-3, ESTADO=0)`... |
| `DVL+EVT_STATUS` | Devuelve en formato compacto (protegido para el límite MQTT de `2048 B`) las reglas habilitadas, el resumen `Habilitados/Deshabilitados` sobre `20` y los 4 disparadores (`DT0`..`DT3`). | `DVL+EVT_STATUS` | *(Ver bloque de ejemplo debajo)* |
| `DVL+EVT_STATUS=<id>` | Devuelve el estado detallado de un evento puntual (`0` a `19`). | `DVL+EVT_STATUS=12` | `=== ESTADO EVENTO EV12 ===`... |
| `DVL+EVT_STATUS=<ini>-<fin>` | Devuelve el estado paginado de un rango de hasta 10 eventos (ej. `0-9` o `10-19`). | `DVL+EVT_STATUS=10-19` | `=== ESTADO EVENTOS EV10..EV19 ===`... |

### Ejemplos Prácticos de Automatización

1. **Alerta de Intrusión por Sensor Magnético BLE Específico:** Si la puerta monitoreada por el sensor con MAC `F074BFF03C91` permanece abierta (`BLE_DOOR:F074BFF03C91 == 1`) por más de 5 segundos, activar una sirena/relé en `GPIO15` durante 30 segundos y enviar alerta MQTT:
   ```text
   DVL+SEVT=0,1,BLE_DOOR:F074BFF03C91,==,1,5,OUT:15:PULSE:30,ONESHOT
   ```
2. **Control de Temperatura en Baliza BLE Específica:** Si la temperatura ambiental medida por el sensor BLE `D47DA699A56B` supera los 28 °C continuamente durante 10 segundos, emitir alerta inmediata por MQTT y repetir cada 5 minutos:
   ```text
   DVL+SEVT=1,1,BLE_TEMP:D47DA699A56B,>,28.0,10,MQTT,REPEAT:300
   ```
3. **Accionamiento Programado por Fecha y Hora (`DT0`) con Franja Horaria:** Programar el índice `DT0` para ejecutarse todos los días a las `09:00:00` hora local de Argentina (`UTC-3`, equivalente a `12:00:00 UTC`) y activar una salida en `GPIO15` durante 20 segundos:
   ```text
   DVL+SDT=0,09:00:00,-3
   DVL+SEVT=2,1,DT0,==,1,0,OUT:15:PULSE:20,ONESHOT
   ```
4. **Corte de Energía Principal:** Si la alimentación cae por debajo de 11.5 V durante más de 30 segundos, notificar por MQTT:
   ```text
   DVL+SEVT=3,1,VPRIN,<,11.5,30,MQTT,ONESHOT
   ```

### Ejemplo de salida del comando `DVL+EVT_STATUS`
```text
=== ESTADO MOTOR DE EVENTOS (PLC) ===
EV0:ON VPRIN(12.20)<11.50 NO TON:0/30s DISP:NO
EV1:ON BLE_DOOR:F074BFF03C91(1.00)==1.00 OK TON:5/5s DISP:SI GPIO15=1(P)
EV2:ON DT0(0.00)==1.00 NO TON:0/0s DISP:NO GPIO15=0
Habilitados: 3/20 | Deshabilitados: 17/20
--- DISPARADORES FECHA/HORA (DT) ---
RTC=2026-11-18 14:22:10 UTC
DT0=*-*-* 09:00:00 (UTC-3, ESTADO=0)
DT1=2026-11-20 14:30:00 (UTC, ESTADO=0)
DT2=DESHABILITADO
DT3=DESHABILITADO
```

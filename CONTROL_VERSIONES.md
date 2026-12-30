# Control de Versiones de Firmware — IoT Lite (LILY-GO)

> **Documento operativo para Producción y Soporte Técnico**  
> **Versión vigente recomendada:** `V10.00.00`  
> **Rango documentado:** `V01.03.01` → `V10.00.00`  
> **Plataforma hardware:** ESP32 / SIM7000G (TCSA Ingeniería — IoT Lite)

Este documento resume las funcionalidades, comandos, cambios incompatibles (*breaking changes*), funciones eliminadas y errores críticos conocidos en cada versión del firmware **IoT Lite (LILY-GO)**. Se referencia exclusivamente por **número de versión de firmware** para evitar ambigüedades durante la fabricación, el soporte en campo y las actualizaciones OTA/USB.

---

## 1. Política de Versionado SemVer (`VXX.YY.ZZ`)

El firmware adopta el esquema semántico `V<MAJOR>.<MINOR>.<PATCH>`:

- **`MAJOR` (`XX`) — Cambio incompatible:** modifica contratos MQTT (campos JSON eliminados o renombrados, cambios de unidad, cambios de tópico), elimina comandos, cambia unidades de reglas almacenadas en NVS o altera requisitos de hardware/particiones. **Requiere revisar plataforma y configuración del equipo antes de actualizar.**
- **`MINOR` (`YY`) — Nueva funcionalidad retrocompatible:** incorpora nuevos comandos, protocolos, modos de operación o mejoras de coexistencia sin romper integraciones previas.
- **`PATCH` (`ZZ`) — Corrección de errores:** resuelve fallas de estabilidad, seguridad de memoria, reloj, conectividad o reportes manteniendo compatibilidad funcional.

### Cómo usar esta guía antes de actuar

1. **Producción (equipos nuevos):** grabar siempre la versión vigente recomendada (**`V10.00.00`**) con la tabla de particiones personalizada (`partitions.csv` de `1.625 MB`).
2. **Soporte (actualización en campo):** consultar la **Sección 2 (Incompatibilidades)** y la **Sección 4 (Checklist previo)** comparando la versión actual reportada en el JSON `keep-alive` (`"Version"`) frente a la versión destino.
3. **Verificación de funciones:** usar la **Sección 3 (Matriz por versión mínima)** cuando un cliente solicite un comando o reporte específico.

---

## 2. Matriz de Incompatibilidades, Cambios Disruptivos y Funciones Eliminadas

Revisar obligatoriamente esta tabla antes de actualizar equipos desplegados o integrar la plataforma MQTT con una versión nueva de firmware.

| Versión | Tipo | Qué cambió o se eliminó | Impacto en Plataforma / Campo / NVS | Acción Requerida (Producción / Soporte) |
| :--- | :--- | :--- | :--- | :--- |
| **`V10.00.00`** | `BREAKING` | Tópico MQTT del Motor de Eventos migrado de `DVL/LILY-GO/<ID>/EVENTOS` a **`DVL/LILY-GO/<ID>/EVENTOS/EV<id>`** (`EV0..EV19`), y agregado estado **`"event-cleared"`** al normalizarse o deshabilitar una regla disparada. | Suscripciones fijas a `.../EVENTOS` dejarán de recibir alertas de reglas `EV0..EV19`. | Actualizar plataforma/broker a `DVL/LILY-GO/+/EVENTOS/+` (o `.../EVENTOS/EV<id>`) y manejar `"status": "event-cleared"`. |
| **`V09.00.00`** | `ELIMINADO` | Eliminado definitivamente el campo JSON `"rawHex"` en todos los reportes BLE (reduce `82 B` por trama IP/TCP). | Plataformas o herramientas que almacenaban `"rawHex"` dejarán de recibirlo. | Confirmar en plataforma que no existe dependencia de `"rawHex"` antes de migrar. |
| **`V09.00.00`** | `CAMBIO DEFAULTS` | Intervalo `DVL+STIME` por defecto de fábrica pasó de `60 s` a **`300 s`** (5 min). `mqtt.setKeepAlive()` subió de `30 s` a `120 s`. | Equipos nuevos (o con NVS limpia) publican sensores cada `5 min` salvo que se configure `DVL+STIME`. | Los equipos existentes conservan su `"time"` en NVS; si se requiere `60 s` en nuevos, enviar `DVL+STIME=60`. |
| **`V08.00.00`** | `BREAKING` | Eliminados los campos JSON `"% bat"` y `"battery_valid"` en todos los reportes BLE. Se publica únicamente `"battery_mv"` (en mV). | Dashboards o parsers que lean `"% bat"` dejarán de recibir el valor. | Actualizar la plataforma para calcular el porcentaje de batería a partir de `"battery_mv"`. |
| **`V08.00.00`** | `BREAKING` | La variable `BLE_BAT` del Motor de Eventos (`DVL+SEVT`) cambió de unidad: pasó de **`%`** a **`mV`**. | Reglas NVS existentes (ej. `BLE_BAT < 20`) se evaluarán siempre como verdaderas o dejarán de coincidir correctamente. | Reprogramar toda regla `DVL+SEVT` que use `BLE_BAT` a umbrales en milivoltios (ej. `< 2500`). |
| **`V08.00.00`** | `ELIMINADO` | Deshabilitado el parser BLE legacy *Manufacturer Data* de 7 bytes (no validado). | Dispositivos antiguos sin trama válida (`620A` / `EA01` / `FEAB`) ya no se reportan. | Validar en banco únicamente sensores compatibles MOKO/DVL/PaPeR/MK con trama soportada. |
| **`V08.00.00`** | `CAMBIO CONTRATO` | El envío BLE pasó de publicar en cada escaneo a publicación periódica alineada con `DVL+STIME` (con 1.ª lectura inmediata y alertas instantáneas de cambio de puerta `EA01`/`620A`). | Cambia la frecuencia esperada de mensajes BLE en el broker MQTT. | Ajustar reglas de inactividad/timeout en plataforma acorde a `DVL+STIME`. |
| **`V07.22.00`** | `CAMBIO CONTRATO` | Los sensores BLE multi-UUID (MOKO H4 Pro) pasan a publicar en subtópicos descriptivos por trama: `.../BLE/<MAC>/INFO` (`0x40`), `/IBEACON` (`0x50`), `/ACCEL` (`0x60`) y `/TH` (`0x70`). Los mono-UUID (`EA01`, `620A`) permanecen en `.../BLE/<MAC>`. | Se evita la sobreescritura en servidor entre tramas distintas del mismo sensor; parsers suscriptos solo a `.../BLE/<MAC>` no verán tramas H4 Pro. | Actualizar suscripciones y mapeos en plataforma para procesar los subtópicos `/INFO`, `/IBEACON`, `/ACCEL` y `/TH`. |
| **`V07.21.00`** | `CAMBIO DEFAULTS` | Credenciales WiFi de fábrica pasan a estar vacías (`""`, sin SSID ni password precargados; reemplaza `"TCSA Invitados"` introducido en `V07.19.00`). | Un equipo recién grabado no intenta conectarse a ninguna red WiFi por defecto. | En producción o instalación, cargar WiFi mediante portal AP o mediante `DVL+SWIFI` (disponible desde `V08.01.00`). |
| **`V07.21.00`** | `CAMBIO CONTRATO` | `DVL+EN_BLE=1` deja de deshabilitar automáticamente `EN_SENSOR`, `EN_SERIAL` y `EN_MODBUS`. | Ahora pueden convivir varios módulos habilitados de forma simultánea. | Si no se desea reportar un módulo previo al activar BLE, deshabilitarlo explícitamente (`DVL+EN_...=0`). |
| **`V07.19.15`** | `ELIMINADO` | Eliminados los comandos `DVL+SENVIO_MODBUS` y `DVL+QENVIO_MODBUS`, así como la publicación inmediata por cambio de dato y el modo `DIRECTO`/`COLA` (solo presentes entre `V07.19.00` y `V07.19.11`). | Modbus publica únicamente al cumplirse `DVL+STIME`. Los comandos eliminados ya no son reconocidos. | Retirar scripts o procedimientos de soporte que envíen `DVL+SENVIO_MODBUS` / `DVL+QENVIO_MODBUS`. |
| **`V07.19.15`** | `ELIMINADO` | Eliminado el campo `"Version"` de los JSON de `DS18B20`, `SERIAL` y `MODBUS`. | Se conserva únicamente dentro del JSON de `keep-alive`. | Consultar la versión de firmware exclusivamente en el mensaje `keep-alive`. |
| **`V07.19.11`** | `ELIMINADO` | Eliminados los campos `"Tension_principal"` y `"Tension_backup"` de los JSON de `DS18B20`, `SERIAL` y `MODBUS`. | Se conservan únicamente dentro del JSON de `keep-alive`. | Leer las tensiones de alimentación desde `keep-alive`. |
| **`V07.19.10`** | `CAMBIO DEFAULTS` | El intervalo `keep-alive` por defecto pasó de `300 s` a `900 s`. Además, entre `V07.19.10` y `V07.20.02`, H4 Pro publicó únicamente trama `0x70` (las tramas `0x40`/`0x50`/`0x60` se rehabilitaron en `V07.21.00`). | Menor frecuencia base de `keep-alive` si no se configura `DVL+SKA`. | En despliegues que requieran `300 s`, configurar explícitamente `DVL+SKA=300`. |
| **`V07.19.00`** | `BREAKING` | Formato Modbus completamente rediseñado: hasta 25 consultas (`idx 1..25`) publicadas individualmente en `DVL/LILY-GO/<ID>/MODBUS/<idx>` con nuevos campos (`consulta`, `respuesta`, `datos_hexa`, `date_respuesta`, `baud`, `paridad`). | Incompatible con parsers diseñados para el formato Modbus único anterior a `V07.19.00`. | Adaptar la integración de plataforma antes de migrar equipos con Modbus desde versiones `< V07.19.00`. |
| **`V07.17.00`** | `BREAKING` | El filtro de nombre BLE reemplazó `"PaPeR"` por `"DVL"` de forma temporal (únicamente en `V07.17.00`). | Los sensores `PaPeR` dejaron de reportarse en esa versión exacta. | No utilizar `V07.17.00`. Se restauró `"DVL"` o `"PaPeR"` en `V07.17.01` y se amplió a `"MK"` en `V08.00.00`. |
| **`V07.15.07`** | `HARDWARE-FLASH` | Los pines `GPIO35` y `GPIO36` quedan reservados exclusivamente para `TensionAlimentacion` (`Tension_principal` y `Tension_backup` en `keep-alive`). El ADC de usuario queda limitado a `GPIO34` y `GPIO39`. | Cambia la asignación física de canales analógicos respecto de versiones anteriores. | Verificar cableado de entradas analógicas de usuario en `GPIO34` / `GPIO39`. |
| **`V04.01.01` / `V04.01.02`** | `HARDWARE-FLASH` | Tabla de particiones personalizada obligatoria (`partitions.csv`: `app0`/`app1` de `1.625 MB` con base en `0x10000` y `SPIFFS` de `704 KB`). Tópicos MQTT normalizados a **MAYÚSCULAS** (`DVL/LILY-GO/<ID>/...`). | Imposible compilar o actualizar por FOTA directa desde equipos con partición estándar de `1.25 MB`. Tópicos previos en minúsculas dejan de coincidir. | Equipos `< V04.01.01` deben regrabarse por USB con el esquema `partitions.csv` y actualizar suscripciones a MAYÚSCULAS. |

---

## 3. Matriz Rápida de Funcionalidades y Comandos por Versión Mínima

### 3.1 Conectividad WiFi, Celular y Failover

| Funcionalidad / Comando | Versión Mínima | Notas de Compatibilidad / Cambios Posteriores |
| :--- | :--- | :--- |
| GNSS no bloqueante (`1 Hz`), `DVL+EN_GPS=0 / 1 / 2`, `DVL+SGPS_TIME=<seg>[,<reintento>]`, `DVL+QGPS_TIME`, `DVL+GPS_FIX` y `DVL+QGPS` | **`V09.02.00`** | Multi-constelación (`AT+CGNSMOD=1,1,1,0`), validación de `HDOP`/satélites, no bloquea WiFi/MQTT y en reintentos GPRS guarda reportes (incluido `/EVENTOS`) en Flash SPIFFS hasta reconectar. |
| Reporte de progreso y estado FOTA en `DVL/LILY-GO/<ID>/FOTA/STATUS` (cada `5 %`, `completed` post-reinicio, `error_code`) + `mux=1` GPRS + `Update.abort()` | **`V09.01.00`** | Ejecución desacoplada en `loop()`, validación `HTTP 200`, diagnóstico real `Update.errorString()` y persistencia de `"fota/url"` únicamente tras éxito. |
| `mqtt.setKeepAlive(120)` + backoff progresivo NTP (`60 s` → `5` → `15` → `60 min`) + `DVL+STIME` default `300 s` | **`V09.00.00`** | Optimización de consumo celular: reduce pings MQTT y elimina reintentos continuos de `+CNTP: 64`. |
| Failover automático WiFi sin Internet → Módem celular (tras 3 fallos MQTT) | **`V08.01.00`** | Desconecta STA sin borrar NVS y conmuta a GPRS si `en_modem == 1`; reintento WiFi horario solo si hay SSID cargado. |
| `DVL+SWIFI=<ssid>,<password>` y `DVL+QWIFI` | **`V08.01.00`** | Aplicación diferida tras ACK MQTT; admite red abierta y borrado con `DVL+SWIFI=,`. `QWIFI` devuelve SSID, `PASS` visible, estado STA/IP/RSSI y transporte activo. |
| Credenciales WiFi de fábrica vacías (`""`) | **`V07.21.00`** | Reemplaza el valor por defecto `"TCSA Invitados"` de `V07.19.00`. |
| Gestión celular optimizada (CNMP/CMNB, ventana 45 s / sondeo 3 s, caché de estado) | **`V07.18.00`** | Estabilizada la secuencia de encendido/apagado del SIM7000G en `V07.19.04`. |
| Modo AP Bridge (`DVL+EN_WIFI=2`), encolamiento de comandos satelitales, proxy FOTA y `/time` | **`V05.01.04` – `V07.01.06`** | Incorporado progresivamente: AP Bridge (`V05.01.04`), cola de comandos (`V05.02.01`), proxy FOTA (`V07.01.03`), `/time` (`V07.01.04`) y retransmisión serial plana (`V07.01.06`). |
| `DVL+EN_MODEM` y `DVL+EN_GPS` | **`V03.06.01`** | Permiten habilitar o deshabilitar selectivamente el módem celular y el GNSS. |
| Botón AP (`GPIO0`) en tarea paralela no bloqueante | **`V02.03.06`** | Interrumpe fases bloqueantes para ingresar al portal de configuración AP. |

### 3.2 Bluetooth Low Energy (BLE MOKO)

| Funcionalidad / Comando | Versión Mínima | Notas de Compatibilidad / Cambios Posteriores |
| :--- | :--- | :--- |
| Eliminación definitiva de `"rawHex"` en JSON BLE | **`V09.00.00`** | Ahorra `82 B` por trama IP/TCP (cambio `MAJOR`). |
| Coexistencia WiFi/BLE (~40 % *duty cycle*) y pausa automática en FOTA WiFi | **`V08.00.00`** | `interval=100`, `window=40`, pausa de `300 ms` entre ventanas de `5 s`; `setMaxResults(64)` sin `stop()` concurrente. |
| `DVL+DBG_BLE=0 / 1 / 2` y `DVL+QDBG_BLE` | **`V08.00.00`** | `0` = deshabilitado, `1` = solo BLE compatibles, `2` = todo BLE visible. |
| Reporte `battery_mv` único (sin `"% bat"`), filtro `"MK"` con trama válida y alertas instantáneas de puerta | **`V08.00.00`** | `BREAKING` respecto de `<= V07.22.01` (ver Sección 2). |
| Publicación periódica BLE alineada a `DVL+STIME` (con 1.ª lectura inmediata) | **`V08.00.00`** | Evita duplicar publicación cuando coinciden cambio de puerta y vencimiento de `STIME`. |
| Subtópicos descriptivos H4 Pro (`INFO`, `IBEACON`, `ACCEL`, `TH`) | **`V07.22.00`** | Aplica a sensores multi-UUID (`0x40`/`0x50`/`0x60`/`0x70`). Mono-UUID (`EA01`/`620A`) sigue en `/BLE/<MAC>`. |
| Convivencia libre `DVL+EN_BLE=1`, caché LRU 32 MAC y todas las tramas H4 Pro (`0x40/50/60/70`) | **`V07.21.00`** | En `V07.19.10`–`V07.20.02` solo se publicaba `0x70`. |
| Escaneo NimBLE no bloqueante sincronizado con `onScanEnd` y mutex FreeRTOS | **`V07.20.02`** | Corrige reinicio Core 0 presente en `V07.20.00`–`V07.20.01`. |
| Sensor MOKO Door (`0x620A`) integrado en flujo `BLE_MOKO` | **`V07.16.05`** | Incluye `door` y `door_open` en `EA01` desde `V07.19.10`; rango validado `1000..15000 mV` desde `V08.00.00`. |
| Soporte BLE MOKO L02S / PaPeR / H4 Pro (por `Frame Type`) | **`V02.01.01` – `V02.03.01`** | Múltiples balizas PaPeR en `V02.02.04`; agnóstico al modelo por `Frame Type` en `V02.03.01`; filtro `"DVL"`/`"PaPeR"` en `V07.17.01`. |

### 3.3 Modbus RTU y Expansora Serial (UART2)

| Funcionalidad / Comando | Versión Mínima | Notas de Compatibilidad / Cambios Posteriores |
| :--- | :--- | :--- |
| Modbus de 25 slots (`idx 1..25`) en `/MODBUS/<idx>` y paridad (`DVL+SPARITY_MODBUS` / `DVL+QPARITY_MODBUS`) | **`V07.19.00`** | Paridad `NONE`/`EVEN`/`ODD` independiente del baud compartido. Desde `V07.19.15` publica **solo por `STIME`** (`SENVIO_MODBUS`/`QENVIO_MODBUS` eliminados). |
| Vaciado de buffer RX Modbus, validación `qty`, drenado Flash por lotes y paquete máximo ampliado (`2 KB`) | **`V07.20.01`** | Mejora fiabilidad de tramas largas y evita bloqueo al drenar cola SPIFFS. |
| Energización en caliente de expansora (`GPIO23`) en `DVL+EN_SERIAL=1 / 2` | **`V07.22.01`** | No corta `GPIO23` al ejecutar `DVL+EN_SERIAL=0`; asegura `OUTPUT` en `DVL+EXP_RESET`. |
| Tópico `/SERIAL` corregido en publicaciones offline `S0..S15` | **`V07.19.06`** | Evita desvío de tramas `SERIAL` al vaciar cola Flash. |
| `DVL+SBAUD=<baud>`, `DVL+QBAUD` y Bridge Serial (`DVL+EN_SERIAL=2`) | **`V04.03.01`** | Buffer RX UART2 ampliado a `2 KB` para filtrado de tramas incompletas. |

### 3.4 Motor de Eventos (Micro-PLC)

| Funcionalidad / Comando | Versión Mínima | Notas de Compatibilidad / Cambios Posteriores |
| :--- | :--- | :--- |
| Subtópicos jerárquicos `.../EVENTOS/EV<id>` (`EV0..EV19`) y estado `"event-cleared"` | **`V10.00.00`** | Evita sobreescritura de alarmas en servidor; emite `"event-cleared"` al normalizarse o deshabilitar una regla previamente disparada (sin repetir acciones físicas). |
| Motor de Eventos ampliado a **20 reglas** (`EV0..EV19`), NVS binario compacto y `DVL+EVT_STATUS=<id / ini-fin>` | **`V09.00.00`** | Blob de `40 B` por regla (`putBytes`/`getBytes`), migración automática desde `EV0..EV3` legacy, caché BLE de `32` dispositivos y protección de límite MQTT (`2048 B`). |
| `BLE_BAT` en milivoltios (`mV`) con protección `hasBat` | **`V08.00.00`** | Evita falsos disparos con `0.0f` ante tramas sin tensión (ej. `0x50`). Incompatible con reglas previas en `%`. |
| Protección de actualización parcial `door`/`mov` desde tramas BLE auxiliares | **`V07.22.00`** | Tramas `0x40`/`0x70` ya no pisan con `0` los estados previos de puerta/movimiento. |
| `VBACK` unificado entre `keep-alive` y `MotorEventos` | **`V07.21.00`** | Aplica la misma regla de tensión de respaldo (`4.208701 V` cuando `VPRIN > 4.5 V`). |
| Franja horaria opcional en `DVL+SDT=<idx>,<hora>,<tz>` | **`V07.20.00`** | Ejemplo de formato con desplazamiento horario: `DVL+SDT=0,09:00:00,-3`. |
| Motor de Eventos `EV0..EV3` y disparadores `DT0..DT3` (`DVL+SEVT`, `QEVT`, `EVT_STATUS`, `SDT`, `QDT`) | **`V07.19.01`** | Fuentes: `VPRIN`, `VBACK`, `ADC0`/`ADC1`, `DI1`/`DI2`/`BTN`, `TEMP`, `S0..S15`, BLE MOKO por MAC, `TEMP_MCU`, `HEAP`. |

### 3.5 Reloj, Keep-Alive, Alimentación, ADC y Diagnóstico

| Funcionalidad / Comando | Versión Mínima | Notas de Compatibilidad / Cambios Posteriores |
| :--- | :--- | :--- |
| Vigencia TTL de 8 h para prioridad de fuente horaria en `ClockSync` | **`V07.22.01`** | Permite resincronizar por `GPS`/`RED` al expirar la prioridad previa. |
| Secuencia continua de `index` y validación estricta `DVL+STIME > 0` / `DVL+ID` | **`V07.22.01`** | Elimina saltos de índice y valores vacíos o con espacios en `ID`. |
| `DVL+SKA=<seg>` y `DVL+QKA` (intervalo de `keep-alive`) | **`V07.19.03`** | Default cambiado de `300 s` a `900 s` en `V07.19.10`. |
| Sincronización UTC robusta en GSM (`ClockSync`: `+CNTP`, `*PSUTTZ`, GPS) | **`V07.18.05`** | Deja de usar `+CCLK` para fijar el reloj evitando desfases por hora local. |
| Calibración ADC con `Vref` interno (`esp_adc_cal`, 64 muestras) | **`V07.18.01`** | Mayor precisión de lectura analógica sin retardos bloqueantes. |
| `DVL+MODEM_TECH`, `DVL+DBG_MODEM` y `DVL+MODEM_STATUS` | **`V07.18.00`** | Selección de tecnología celular y diagnóstico en tiempo real del módem. |
| `Tension_principal` y `Tension_backup` en `keep-alive` (`GPIO35`/`GPIO36`) | **`V07.15.07`** | Cálculo corregido en `V07.16.01`; simulación `4.208701 V` cuando `VPRIN > 4.5 V` desde `V07.19.10`. |
| Subtópicos MQTT y familia de comandos `DVL+` | **`V03.05.15`** | Tópicos pasados a MAYÚSCULAS desde `V04.01.02`. |
| Detalle de conectividad, SIM (`IMEI`/`IMSI`/`ICCID`) y señal (`RSRP`/`RSRQ`/`RSSI`) en `keep-alive` | **`V03.01.01` – `V03.03.01`** | Patrones de parpadeo LED diferenciados agregados en `V03.04.01`. |
| ADC configurable (`DVL+SFIL`, `SALI`, `SFACTOR`, `STADC`, `EN_ADC`) | **`V01.04.02` – `V02.02.02`** | Habilitación independiente del módulo ADC desde `V02.02.02`. |

---

## 4. Guía de Soporte en Campo: Bugs Críticos Conocidos y Actualización

| Versión en Campo | Severidad | Síntoma / Problema Conocido | Versión Mínima que Corrige | Recomendación de Soporte |
| :--- | :--- | :--- | :--- | :--- |
| **`V07.18.00` / `V07.18.01`** | `CRÍTICO` | **1) WiFi sin Internet ("WiFi Zombie"):** si el router sigue encendido pero sin salida a Internet/MQTT, el equipo no conmuta al módem celular.<br>**2) Apagado tras GPS:** carrera de apagado/encendido del SIM7000G en `modemRestart()` que puede dejar el módem apagado.<br>**3) Watchdog `IDLE1`:** posibles reinicios por *task starvation* en `loop()`. | **`V08.01.00`** (WiFi→GPRS)<br>**`V07.19.04`** (módem)<br>**`V07.19.05`** (TWDT) | Actualizar la flota a **`V10.00.00`**. Si usa BLE o `EVENTOS`, validar compatibilidad `V08.00.00` (`battery_mv` / `BLE_BAT`), `V09.00.00` (sin `rawHex`) y `V10.00.00` (`/EVENTOS/EV<id>`). |
| **`V07.18.00` – `V07.18.01`** | `ALTA` | **Hora errónea en GSM:** el comando `+CCLK` puede devolver hora local en lugar de UTC, desplazando los *timestamps*. | **`V07.18.05`** | Actualizar a **`V10.00.00`** (incluye `ClockSync` UTC + TTL 8 h + backoff NTP). |
| **`V07.20.00` – `V07.20.01`** | `CRÍTICO` | **Reinicio inmediato al habilitar BLE:** *panic* en Core 0 (`LoadProhibited` *use-after-free* en NimBLE). | **`V07.20.02`** | Actualizar a **`V10.00.00`**. No desplegar `V07.20.00` ni `V07.20.01` con BLE activo. |
| **`V07.19.00` – `V07.19.05`** | `MEDIA` | Reportes offline `S0..S15` enviados al tópico incorrecto (en lugar de `/SERIAL`) y posibles reinicios falsos por `MQTT_TIMEOUT`. | **`V07.19.06`** | Actualizar a **`V10.00.00`**. |
| **`V07.17.00`** | `MEDIA` | No detecta sensores BLE con nombre `"PaPeR"` (filtro restringido solo a `"DVL"`). | **`V07.17.01`** | Actualizar a **`V10.00.00`**. |
| **`V07.23.00`** *(rama `Test-P`)* | `NO DESPLEGAR` | Versión intermedia de desarrollo con `setMaxResults(0)` / `stop()` concurrente, `BLE_BAT` aún en `%` vs `mV` y sin pausa BLE durante FOTA WiFi. | **`V08.00.00`** | **No instalar en clientes.** Consolidada y corregida desde **`V08.00.00`** (vigente **`V10.00.00`**). |
| **`<= V09.00.00`** | `MEDIA` | **Falso error `"Espacio insuficiente en particion OTA"` tras FOTA fallida:** sesión `Update` quedaba abierta sin `Update.abort()` y `DVL+FOTA=` guardaba la URL aunque fallara, bloqueando reintentos por `.../FOTA`. | **`V09.01.00`** | Actualizar a **`V10.00.00`** (incluye además progreso FOTA por MQTT cada `5 %`, GNSS no bloqueante y `/EVENTOS/EV<id>`). |

### Checklist previo a actualizar un equipo antiguo a `V10.00.00`

1. **Si proviene de `< V04.01.01`:** flashear físicamente por USB con `partitions.csv` (`1.625 MB`). **No intentar FOTA directa** sobre la tabla antigua de `1.25 MB`.
2. **Si utiliza sensores BLE:** confirmar que la plataforma interprete `"battery_mv"` (sin `"% bat"`), **no dependa de `"rawHex"`** (eliminado en `V09.00.00`) y, para H4 Pro, soporte los subtópicos `/BLE/<MAC>/INFO`, `/IBEACON`, `/ACCEL` y `/TH`.
3. **Si utiliza reglas `MotorEventos` (`DVL+SEVT`) con `BLE_BAT`:** convertir los umbrales de porcentaje (`%`) a milivoltios (`mV`). Las reglas `EV0..EV3` existentes se migran automáticamente al nuevo formato binario compacto NVS.
4. **Si utiliza Modbus y proviene de `< V07.19.00`:** verificar que la plataforma consuma `/MODBUS/<idx>` y el esquema JSON nuevo (`consulta`, `respuesta`, `datos_hexa`, `date_respuesta`, `baud`, `paridad`).
5. **Si proviene de `V07.19.00`–`V07.19.11`:** recordar que `DVL+SENVIO_MODBUS` y `DVL+QENVIO_MODBUS` ya no existen desde `V07.19.15`.
6. **Si requiere WiFi por defecto en campo:** cargar las credenciales tras el flasheo con `DVL+SWIFI=<ssid>,<password>` o portal AP (desde `V07.21.00` el FW no trae SSID precargado).
7. **Si es equipo nuevo y requiere reporte cada `60 s`:** recordar que desde `V09.00.00` el default de fábrica de `DVL+STIME` es **`300 s`** (equipos actualizados conservan su valor guardado en NVS).
8. **Si utiliza alertas del Motor de Eventos:** suscribir la plataforma a **`DVL/LILY-GO/+/EVENTOS/+`** (desde `V10.00.00` publica en `.../EVENTOS/EV<id>`) y procesar el nuevo estado **`"event-cleared"`**.

---

## 5. Historial Técnico Consolidado de Versiones

Ordenado de la versión más reciente (**vigente**) hacia las versiones fundacionales.

### Serie `V10.xx` — Subtópicos Jerárquicos de Eventos y Normalización

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V10.00.00`** *(Vigente / MAJOR)* | **Subtópicos MQTT por regla en Motor de Eventos y estado `"event-cleared"`.** `BREAKING`: migra las alertas de `DVL/LILY-GO/<ID>/EVENTOS` a **`DVL/LILY-GO/<ID>/EVENTOS/EV<id>`** (`EV0..EV19`, comodín `DVL/LILY-GO/+/EVENTOS/+`), evitando sobreescritura de alarmas en el broker/servidor y preservando `doc["topic"]` para drenaje desde Flash SPIFFS. Emite **`"status": "event-cleared"`** en el mismo tópico cuando una regla previamente disparada vuelve a condición normal o se deshabilita (`DVL+SEVT=<id>,0` o sintaxis completa con `en=0`), limpiando su estado dinámico en RAM sin repetir acciones físicas. |

### Serie `V09.xx` — Optimización Celular, FOTA y GNSS No Bloqueante

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V09.02.00`** | **GNSS no bloqueante, multi-constelación y reintento automático.** Reemplaza el `while` bloqueante de `60 s` por máquina de estados a `1 Hz` (`GNSS.cpp`), permitiendo operar WiFi/MQTT, BLE, `MotorEventos` y Serial en paralelo. Habilita GPS+GLONASS+BeiDou (`AT+CGNSMOD=1,1,1,0`), valida rango/calidad (`HDOP <= 5.0` o `usat >= 4`, guardando mejor candidato), agrega `DVL+EN_GPS=2` (solo sin coordenadas válidas), `DVL+SGPS_TIME=<30..180>[,<0 / 300..604800>]`, `DVL+QGPS_TIME`, `DVL+GPS_FIX`, `DVL+QGPS` y validación de rango en `DVL+SLAT`/`SLONG` (origen `MANUAL`). En reintentos sobre celular pausa GPRS/MQTT, guarda todos los reportes en Flash SPIFFS (corrige `"topic"` en `/EVENTOS`) y vacía la cola al reconectar. |
| **`V09.01.00`** | **Progreso y estado FOTA por MQTT + corrección de sesión `Update`.** Publica `started`, `downloading` cada `5 %`, `rebooting`, `completed` post-reinicio y `error` (con `error_code`/`message`) en `DVL/LILY-GO/<ID>/FOTA/STATUS`. Desacopla la ejecución de `mqttCallback()` mediante `requestUpdate()`/`processPending()` en `loop()`, usa `mux=1` en SIM7000G para no tumbar MQTT (`mux=0`), valida `HTTP 200`, reemplaza `Update.end(false)` por `Update.abort()` en todas las ramas de error (con defensa preventiva `if (Update.isRunning()) Update.abort()`), informa el error real de `Update.errorString()` y persiste `"fota/url"` en NVS únicamente tras `Update.end(true)` exitoso. |
| **`V09.00.00`** *(MAJOR)* | **Optimización de consumo celular + Motor de Eventos de 20 reglas.** `BREAKING` / `ELIMINADO`: quita definitivamente `"rawHex"` del JSON BLE y cambia el default de fábrica de `DVL+STIME` de `60 s` a `300 s` (preservando NVS existente). Sube `mqtt.setKeepAlive()` de `30 s` a `120 s` y agrega backoff progresivo NTP en `ClockSync` (`60 s` → `5 min` → `15 min` → `60 min`, o `60 min` desde el 2.º fallo con hora RED/GPS vigente). Amplía `MotorEventos` de `4` a `20` reglas (`EV0..EV19`) y caché BLE a `32` dispositivos sin tocar `partitions.csv`, usando persistencia binaria compacta NVS (`40 B`/regla, migración automática desde `e_0_*..e_3_*` legacy) y `DVL+EVT_STATUS` compacto/paginado (`=<id>` o `=<ini>-<fin>`, seguro para `2048 B`). |

### Serie `V08.xx` — Failover Inteligente y Coexistencia Avanzada

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V08.01.00`** | **Failover WiFi → Celular y gestión WiFi por comando.** Conmutación automática a módem celular tras 3 fallos consecutivos de MQTT sobre WiFi sin Internet (`WiFi.disconnect(true, false)` sin borrar NVS), sincronización de cliente MQTT activo y respeto de `en_modem == 0`. Agrega `DVL+SWIFI=<ssid>,<password>` (con soporte de red abierta y borrado `DVL+SWIFI=,`) y `DVL+QWIFI` (con password visible, estado STA/IP/RSSI y transporte activo). |
| **`V08.00.00`** *(MAJOR)* | **Consolidación y saneamiento de `V07.23.00` (`Test-P`).** `BREAKING`: elimina `"% bat"` y `"battery_valid"` (publica solo `"battery_mv"`), cambia `BLE_BAT` en `MotorEventos` a `mV` (con guardia `hasBat`) y deshabilita parser legacy *Manufacturer Data* de 7 bytes. Agrega publicación BLE alineada a `DVL+STIME` (con 1.ª lectura inmediata y alertas instantáneas de puerta sin duplicación), filtro `"MK"` condicionado a trama válida, `DVL+DBG_BLE`/`DVL+QDBG_BLE`, coexistencia WiFi/BLE (~40 % *duty cycle*), pausa BLE en FOTA WiFi, `setMaxResults(64)` sin `stop()` concurrente, rango `1000..15000 mV` en `620A` y límites de memoria en cachés (`bleDebugSeen` 64, `doorStates` 32 LRU). |

### Serie `V07.20` – `V07.22` — Estabilidad, Subtópicos BLE y Auditorías

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V07.22.01`** | Secuencia continua `index` (sin saltos al vencer `STIME`), energización en caliente de `GPIO23` en `DVL+EN_SERIAL=1 / 2`, validación estricta `DVL+STIME > 0` y normalización `DVL+ID`, limpieza de comandos duplicados (`DVL+QFIL`), corrección batería L02, log Serial BLE filtrado y TTL de 8 h en `ClockSync`. |
| **`V07.22.00`** | Subtópicos BLE descriptivos por UUID para sensores multi-UUID H4 Pro (`INFO`, `IBEACON`, `ACCEL`, `TH`) preservando `/BLE/<MAC>` para mono-UUID (`EA01`, `620A`). Protección de parámetros `hasDoor`/`hasMov` en `MotorEventos::actualizarDatosBLE()`. |
| **`V07.21.00`** | `VBACK` unificado entre `keep-alive` y `MotorEventos`; caché BLE LRU de 32 MAC y reactivación de todas las tramas H4 Pro (`0x40`/`0x50`/`0x60`/`0x70`); convivencia libre de `DVL+EN_BLE=1` con `EN_SENSOR`/`EN_SERIAL`/`EN_MODBUS`; credenciales WiFi de fábrica vacías (`""`). |
| **`V07.20.02`** | Sincronización de fin de escaneo NimBLE mediante callback `onScanEnd` y mutex FreeRTOS. Corrige *panic* Core 0 (`LoadProhibited`) al habilitar BLE. |
| **`V07.20.01`** | Corrección de uso de pila JSON (`DynamicJsonDocument`), escaneo BLE no bloqueante, vaciado de RX Modbus (`256 B` + validación `qty`), tamaño máximo Flash ampliado a `2 KB` y drenado Flash por lotes (`5` paquetes por ciclo). |
| **`V07.20.00`** | Soporte de franja horaria opcional `,<tz>` en el comando `DVL+SDT` (ej. `DVL+SDT=0,09:00:00,-3`) para cálculo interno en UTC. |

### Serie `V07.18` – `V07.19` — Conectividad Celular, Reloj UTC, Modbus 25 Slots y Micro-PLC

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V07.19.15`** | Modbus publica exclusivamente por `DVL+STIME` (elimina publicación inmediata por cambio de dato y los comandos `DVL+SENVIO_MODBUS`/`QENVIO_MODBUS`). Quita `"Version"` de los JSON de `DS18B20`, `SERIAL` y `MODBUS`. |
| **`V07.19.11`** | Quita `"Tension_principal"` y `"Tension_backup"` de los JSON de `DS18B20`, `SERIAL` y `MODBUS` (se mantienen en `keep-alive`). |
| **`V07.19.10`** | Agrega `door` y `door_open` en `EA01`; introduce `Tension_backup` simulada (`4.208701 V`) cuando `Tension_principal > 4.5 V`; cambia `keep-alive` por defecto a `900 s`. (H4 Pro acotado temporalmente a `0x70` hasta `V07.20.02`). |
| **`V07.19.06`** | Corrige el tópico de publicación de `S0..S15` en modo offline para enviarse siempre a `/SERIAL`. |
| **`V07.19.05`** | Agrega `vTaskDelay(1)` en `loop()` para evitar *starvation* de la tarea `IDLE1` (Watchdog). |
| **`V07.19.04`** | Corrige la secuencia de apagado/encendido del módem SIM7000G y evita reinicios falsos por `MQTT_TIMEOUT`. |
| **`V07.19.03`** | Agrega comandos `DVL+SKA` y `DVL+QKA` para configurar el intervalo de `keep-alive`. |
| **`V07.19.01`** | Incorpora el Motor de Eventos programable / Micro-PLC (`EV0..EV3`, `DT0..DT3`, `DVL+SEVT`/`QEVT`/`EVT_STATUS`/`SDT`/`QDT`) y corrige el cálculo GMT tras fix GPS en SIM7000G. |
| **`V07.19.00`** | Amplía Modbus a 25 consultas (`/MODBUS/<idx>`), agrega `DVL+SPARITY_MODBUS`/`QPARITY_MODBUS`, modo `DIRECTO`/`COLA` (eliminado en `V07.19.15`), buffer MQTT de `2 KB`, puerto de pruebas `:1884` y SSID por defecto `"TCSA Invitados"` (luego vaciado en `V07.21.00`). |
| **`V07.18.05`** | Corrige hora UTC en GSM (`ClockSync`: `+CNTP`, respaldo `*PSUTTZ` y GPS; elimina dependencia de `+CCLK`). |
| **`V07.18.01`** | Calibración ADC mediante `Vref` interno (`esp_adc_cal`) con promedio de 64 muestras sin bloqueos. |
| **`V07.18.00`** | Optimización celular SIM7000G (CNMP/CMNB, ventana 45 s / sondeo 3 s, caché de conexión) y comandos `DVL+MODEM_TECH`, `DVL+DBG_MODEM`, `DVL+MODEM_STATUS`. |

### Serie `V07.01` – `V07.17` — Alimentación, MOKO Door y Gateway AP Bridge

| Versión | Resumen Técnico |
| :--- | :--- |
| **`V07.17.01`** | Restaura compatibilidad BLE con sensores `"PaPeR"` junto con `"DVL"`. |
| **`V07.17.00`** | Filtrado BLE solo por `"DVL"` (**no usar** si existen sensores `"PaPeR"`). |
| **`V07.16.05`** | Integra el sensor MOKO Door (`0x620A`) dentro de `BLE_MOKO` (elimina módulo separado `MOKO_Door.*`). |
| **`V07.16.01`** | Corrige el cálculo de lecturas de tensión de alimentación del equipo. |
| **`V07.15.07`** | Incorpora módulo `TensionAlimentacion` (`GPIO35`/`GPIO36`) en `keep-alive` y restringe ADC de usuario a `GPIO34`/`GPIO39`. |
| **`V07.01.03` – `V07.01.06`** | Gateway AP Bridge completo: proxy FOTA, comandos de configuración, autocuración de módem, endpoint `/time` con entrega de comandos pendientes y retransmisión en texto plano hacia MQTT en Bridge Serial. |

### Series Históricas `V01.xx` – `V05.xx` — Hitos Fundacionales

| Rango de Versión | Hitos Principales |
| :--- | :--- |
| **`V05.01.04` – `V05.02.01`** | Modo AP Bridge local (SSID oculto, límite 10 conexiones, HTTP `/retransmit`, `DVL+EN_WIFI=0 / 1 / 2`) y encolamiento/entrega de comandos para satélites. |
| **`V04.03.01`** | Comandos `DVL+SBAUD`/`DVL+QBAUD`, modo `DVL+EN_SERIAL=2` (Bridge Serial) y buffer RX UART2 ampliado a `2 KB`. |
| **`V04.01.01` – `V04.01.02`** | Tabla de particiones personalizada obligatoria (`1.625 MB` app / `704 KB` SPIFFS) y normalización de tópicos MQTT a **MAYÚSCULAS**. |
| **`V03.05.15` – `V03.06.01`** | Subtópicos MQTT, familia de comandos `DVL+`, encendido inteligente del módem y comandos `DVL+EN_MODEM`/`DVL+EN_GPS`. |
| **`V03.01.01` – `V03.04.04`** | Tipo/detalle de conectividad, datos de módem/SIM y niveles de señal en `keep-alive`; corrección de hora en tramas; nuevos patrones LED; corrección de nombre en H4 Pro. |
| **`V02.01.01` – `V02.03.06`** | Integración BLE MOKO L02S, independencia y `DVL+EN_ADC`, corrección de buffer `keep-alive`, múltiples balizas PaPeR, compilación sin debug Serial, decodificación por `Frame Type`, filtro de temperatura y botón AP paralelo no bloqueante. |
| **`V01.03.01` – `V01.06.01`** | Base inicial del firmware, comandos de filtro/alisado/factor/intervalo ADC (`SFIL`, `SALI`, `SFACTOR`, `STADC`) y reporte ADC por MQTT. |

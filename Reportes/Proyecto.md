# RET — Informe de Evidencia de Tiempos

**Grupo:** `María Prieto Ortega` `Mariana Zuluaga Yepes`  ·  **Placa:** `Nucleo-L476RG` - `ESP32-C6 Super Mini`

## 1. El sistema y su conjunto de tareas 

| ID | Requisito |
|---|---|
| REQ-SAMP-01 | Mientras el sistema está activo, deberá ejecutar el muestreo de presión y e-stop cada 1 ms, dentro de un plazo de 1 ms. |
| REQ-CTRL-01 | Mientras el sistema está irrigando, deberá ejecutar el control cada 10 ms, dentro de un plazo de 10 ms. |
| REQ-CONS-01 | Cuando el operador ingrese un comando válido, el sistema deberá procesarlo y mostrar la respuesta correspondiente en la consola. |
| REQ-TEL-01 | Mientras el sistema está activo, deberá publicar telemetría cada 1 s. |
| REQ-HMI-01 | Mientras la HMI está habilitada, deberá actualizar la pantalla cada 500 ms. |
| REQ-FLOW-01 | Cuando se acumulen 100 pulsos de flujo, deberá procesar el lote en la siguiente iteración disponible del superloop. |
| REQ-SAFE-01 | Si se presenta una sobrepresión o se activa la parada de emergencia, el sistema deberá cerrar la válvula para garantizar la seguridad. |
| REQ-ESTOP-01 | Cuando se detecte sobrepresión o se active el e-stop, el sistema deberá llevar la válvula al estado cerrado dentro de 5 ms. |
| REQ-CALIB-01 | Cuando el operador ingrese el comando `calib`, el sistema deberá completar la calibración dentro de 1 s sin bloquear las tareas de muestreo ni control. |
| REQ-SENS-FAULT-01 | Cuando la lectura de presión sea inválida o esté fuera del rango de 0 a 3300 mV, el sistema deberá cerrar la válvula y enclavar el fallo dentro de 5 ms. |
| REQ-WDT-01 | Cuando el hilo de control no renueve el watchdog durante 100 ms, el sistema deberá reiniciarse e inicializar la válvula en estado cerrado. |

### Tareas y tiempos de ejecución en Nucleo-L476RG (Lab 2)

| Tarea | Req. | Tipo | Período / activación | Fecha límite | `C_i` observado | Método |
|---|---|---|---|---|---:|---|
| Muestreo | REQ-SAMP-01 | Duro | 1 ms | 1 ms | 5 µs | Ancho de pulso D3, Logic 2 |
| Control | REQ-CTRL-01 | Duro | 10 ms | 10 ms | 2,5 µs | Ancho de pulso D4, Logic 2 |
| Consola (`help`) | REQ-CONS-01 | Firme | Por evento | No definida | 1,313 ms | Ancho de pulso D5, Logic 2 |
| Consola (`calib`) | REQ-CONS-01 | Firme | Por evento | No definida | 408,882 ms | Tiempo en alto de D5, Logic 2 |
| Telemetría | REQ-TEL-01 | Suave | 1 s | 1 s | 6,1555 ms | Ancho de pulso D6, Logic 2 |
| Lote de flujo | REQ-FLOW-01 | Firme | Cada 100 pulsos | No definida | 70,5 µs | Ancho de pulso D7, Logic 2 |
| Pantalla OLED | REQ-HMI-01 | Suave | 500 ms | 500 ms | 25,06 ms | Ancho de pulso D8, Logic 2 |

### Tareas y tiempos de ejecución en ESP32-C6 (Lab 3)

| Tarea | Requisito | Tipo | Período | Deadline | `C_i` máximo medido |
|---|---|---|---:|---:|---:|
| Muestreo | REQ-SAMP-01 | Duro | 1 ms | 1 ms | 12,937 µs |
| Control PI | REQ-CTRL-01 | Duro | 10 ms | 10 ms | 34,500 µs |
| Consola (`calib`) | REQ-CONS-01 | Firme | Esporádica | No definido | 408,623 ms |
| Telemetría USB | REQ-TELE-01 | Suave | 1 s | Flexible | 50,442 ms |
| Lote de flujo | REQ-FLOW-01 | Suave | Cada 100 pulsos | No definido | No medido |
| Pantalla OLED | REQ-HMI-01 | Suave | 500 ms | 500 ms | No medida en C6 |

> **Nota para Labs 5 y 6:** El análisis de planificabilidad usa los `C_i`
> finales obtenidos mediante instrumentación/tracing en la ESP32-C6:
> muestreo = 12 µs, control = 5 µs y telemetría = 165 µs. Los valores de la
> tabla anterior corresponden a la línea base histórica del Lab 3.

### Tareas y tiempos de ejecución en ESP32-C6 — Labs 4 y 5

| Tarea | Prioridad | Período / deadline | `C_i` máximo |
|---|---:|---|---:|
| `sampling_tid` | 2 | 1 ms / 1 ms | 12 µs |
| `control_tid` | 3 | 10 ms / 10 ms | 5 µs |
| `flow_wq` | 5 | Cada 100 pulsos / no definido | 165 µs |
| `display_tid` | 7 | 500 ms / 500 ms | No medido |
| `telemetry_tid` | 8 | 1 s / 1 s | 165 µs |
| `console_tid` | 9 | Esporádica / no definido | 400,030 ms |

## Tareas Laboratorios

### Diagrama del superloop — Lab 2, tarea A

```mermaid
flowchart TD
    T["Temporizador cada 1 ms: ISR"] --> P["Incrementa ticks_pending y actualiza backlog_peak"]
    F["Flanco de flujo D9 / PC7: ISR"] --> Q["Incrementa flow_pulses"]

    P --> L["Superloop: while (1)"]

    L --> C["Lee consola D5 / PB4"]
    C --> H["Actualiza pantalla OLED D8 / PA9"]
    H --> E["Envía telemetría D6 / PB10"]
    E --> D{"¿Hay tick pendiente?"}

    D -- Sí --> S["Muestrea presión y e-stop D3 / PB3"]
    S --> K{"¿Van 10 muestras?"}
    K -- Sí --> R["Control D4 / PB5 y válvula PA5"]
    K -- No --> B["Revisa y procesa lote de flujo D7 / PA8"]
    R --> B
    D -- No --> B

    Q --> B
    B --> L
```

## Lectura del flujo

- El temporizador genera una interrupción cada 1 ms. La ISR no ejecuta el muestreo: incrementa `ticks_pending` y actualiza `backlog_peak` si se acumulan ticks.

- El superloop recorre siempre el mismo orden: consola, pantalla OLED y telemetría. Después revisa si hay un tick de muestreo pendiente.

- Si existe un tick pendiente, ejecuta el muestreo de presión y e-stop en D3. Cada diez muestras ejecuta además el control en D4 y actualiza la válvula en PA5.

- La entrada de flujo llega por D9/PC7. Su ISR incrementa `flow_pulses`; el superloop revisa ese contador en la tarea de lote de flujo, instrumentada en D7.

- La tarea de flujo se revisa en cada vuelta del ciclo. Cuando no hay tick pendiente, el superloop pasa directamente desde la telemetría hacia la revisión de flujo.

- Como todas las tareas comparten un solo `while (1)`, una tarea lenta bloquea temporalmente a las demás. La actualización de OLED y el comando `calib` pueden retrasar el muestreo y acumular `ticks_pending`.

## 2. ADRs

### ADR-001 — Arquitectura del nodo con kernel multihilo

**Contexto:** En la línea base del superloop de la ESP32-C6, el comando
`calib` bloqueó muestreo y control durante aproximadamente 408 ms. El jitter
máximo de muestreo alcanzó 408,297 ms, el período máximo de control alcanzó
416,317 ms y se acumularon 409 ticks.

**Decisión:** Migrar todas las tareas del superloop a entidades del kernel de
Zephyr. Muestreo se ejecuta en `sampling_thread`; control en
`control_thread`; flujo se procesa en la cola de trabajo privada `flow_wq`;
pantalla, telemetría y consola se ejecutan en sus propios hilos. `main`
solamente inicializa el hardware, inicia el temporizador y retorna.

**Justificación:** En la versión con kernel, incluso durante `calib`, el jitter
máximo de muestreo fue 7 µs, el período máximo de control fue 10,005 ms y
`backlog_peak` permaneció en 0. Esto elimina el bloqueo de aproximadamente
408 ms que afectaba las tareas críticas en el superloop.

**Costo:** La transición desde la liberación de control hasta su inicio tuvo un
máximo de 15 µs. Como control se libera 100 veces por segundo, el costo
estimado es `100 × 15 µs = 1.500 µs/s = 1,5 ms/s`.

**Estado:** Aceptada e implementada.

### ADR-002 — Exclusión mutua mediante `k_mutex` con herencia de prioridad

**Contexto:** Con `k_sem`, control esperó 13,086 ms por un recurso compartido,
superando su deadline de 10 ms.

**Decisión:** Usar `k_mutex`, no `k_sem`, para recursos compartidos entre
tareas de diferente prioridad.

**Justificación:** Con `k_mutex`, control esperó 3,056 ms y la sección crítica
del hilo bajo tuvo `B = 3,046 ms`. El RTA calculó
`R_control = 5,523 ms < 10 ms`.

**Estado:** Aceptada e implementada.

### ADR-003 — Captura CTF en RAM para ESP32-C6

**Contexto:** La guía del Lab 5 usa un ESP32-S3 con un puerto para consola y
otro para CTF. La ESP32-C6 Super Mini tiene un único USB Serial/JTAG, por lo
que no fue posible transmitir CTF continuamente por UART sin perder la consola.

**Decisión:** Configurar CTF para almacenar eventos en un búfer de RAM de
65.536 bytes. El búfer se extrajo después mediante JTAG/GDB y se decodificó
con `trace_viewer.py`.

**Justificación:** La captura conservó eventos de ISR, cambios de contexto,
estados `ready`, `running` y `blocked`, semáforos y nombres de hilos. El costo
observado fue un aumento de jitter máximo de muestreo de 7 µs a 43 µs.

**Limitación:** El búfer se llenó y conservó una ventana de aproximadamente
3,14 s; además, JTAG detiene temporalmente el procesador durante la extracción.

**Estado:** Aceptada e implementada para la ESP32-C6 Super Mini.

### ADR-005 — Corrección de `calib` y e-stop en la fuente del retraso

**Contexto:** En el superloop, `calib` ejecutaba 1000 rondas de espera activa y
bloqueaba muestreo y control durante aproximadamente 417 ms. Una primera
versión con `k_usleep(400)` redujo la CPU de calibración a 3 ms, pero el tick
de 1 kHz redondeó cada espera y la duración total creció a aproximadamente
2,01 s, incumpliendo REQ-CALIB-01.

**Decisión:** Ejecutar `calib` en `calib_tid`, un hilo de prioridad baja
activado por semáforo. Dentro de ese hilo se usa `k_busy_wait(400)` en cada
ronda. Muestreo y control tienen mayor prioridad, por lo que pueden
interrumpir la calibración. El e-stop y la sobrepresión cierran la válvula
directamente desde `task_sampling()`.

**Justificación:** En la versión final, `calib` duró 407.988 µs y consumió
406.550 µs de CPU, cumpliendo el plazo de 1 s. Durante la prueba,
`backlog_peak=0` y el jitter máximo de muestreo fue 7 µs. El e-stop alcanzó
la válvula en 3 µs, menor que el plazo de 5 ms.

**Costo y supuesto:** La calibración consume aproximadamente 406 ms de CPU
por ejecución. El análisis de carga deja 537,335 ms de CPU por segundo con
las dos tareas adicionales; por tanto, una calibración por segundo cabe en el
presupuesto. Solicitudes repetidas a una tasa mayor requerirían limitar la
frecuencia del comando.

**Requisitos afectados:** REQ-CALIB-01 y REQ-ESTOP-01.

**Estado:** Aceptada e implementada. REQ-CALIB-01 cumple con la medición final
de 407,988 ms; REQ-ESTOP-01 cumple con 3 µs.

### ADR-006 — Estado seguro y watchdog del nodo

**Contexto:** El e-stop protege ante sobrepresión, pero no cubre el caso en que
el hilo de control se detenga por un bloqueo o fallo de software. Además, una
lectura inválida del sensor no debe usarse para abrir la válvula.

**Decisión:** El estado seguro del nodo es válvula cerrada (`duty_pct = 0` y
GPIO de válvula en bajo). El watchdog de hardware se configura con un timeout
de 100 ms y solo se alimenta desde `control_thread`. Al arrancar, la salida de
la válvula se inicializa inactiva. Una lectura de presión inválida o fuera del
rango 0–3300 mV enclava `sensor_fault`, activa el e-stop y ordena el cierre
inmediato de la válvula.

**Justificación:** La prueba `watchdog test` cerró la válvula, detuvo la
alimentación del watchdog y produjo el reinicio `TG0_WDT_HPSYS`; después del
reinicio el firmware informó `watchdog armed: 100 ms`. En la prueba de fallo
de sensor, la válvula cerró en 4 µs, menor que el límite de 5 ms, con
`backlog_peak=0` y jitter de muestreo de 7 µs.

**Limitación:** La evidencia confirma el estado seguro a nivel de firmware y
GPIO. Para una válvula física, el diseño de hardware deberá usar una válvula
normalmente cerrada o una etapa con pull-down/fail-safe, de forma que una
pérdida total de alimentación también cierre físicamente la válvula.

**Requisitos afectados:** REQ-SAFE-01, REQ-ESTOP-01, REQ-SENS-FAULT-01 y
REQ-WDT-01.

**Estado:** Aceptada e implementada en la ESP32-C6. La verificación física
con una válvula real queda pendiente.

## 3. Evidencia por semana

### Semana 2 — Línea base del superloop  
**Requisitos verificados:** REQ-SAMP-01, REQ-CTRL-01, REQ-FLOW-01.

**Placa:** Nucleo-L476RG  
**Instrumento:** Logic 2  
**Señales:** D3 muestreo, D4 control, D5 consola, D6 telemetría,
D7 lote de flujo, D8 OLED y D9 entrada de flujo.

| **Medición** | **Valor obtenido** | **Referencia** |
|---|---:|---|
| Período real de muestreo, promedio | **999 µs** | 1000 µs |
| Jitter máximo de muestreo durante ≥ 30 s | **22 870 µs** | Línea base con OLED y caché |
| Latencia ISR → servicio del superloop, pulso de flujo | **12.5 µs** | D9 → D7 |
| Jitter máximo de muestreo con la caché flash desactivada | **24 580 µs** | Aumentó ≈ 1710 µs frente a la línea base |
| Jitter de muestreo con el comando bloqueante activo | **431 332 µs** | Comando `calib` |
| `backlog_peak`, inactivo → durante el comando bloqueante | **30 → 432 ticks** | Contador interno del firmware |

> **Criterio usado para jitter máximo tardío:**
>
> `jitter = período máximo observado − 1000 µs`
>
> Este valor indica cuánto se retrasó la ejecución de muestreo frente a su
> período nominal de 1 ms.

La frecuencia media se mantuvo cercana a 1 kHz, pero la actualización de la OLED produjo huecos de hasta 25.58 ms en D3. El comando `calib` bloqueó el único superloop durante 408.882 ms, acumuló 432 ticks y retrasó tanto el muestreo como el control.

### Análisis de causa raíz del comando `calib`

En `firmware/superloop/src/main.c:409`, la función `cmd_calib()` ejecuta
`k_busy_wait(400)` dentro de un ciclo de 1000 rondas. Esto bloquea el
superloop aproximadamente 400 ms. El comando se invoca desde
`console_handle()` en la línea 434 y la consola se ejecuta dentro del único
`while (1)` en la línea 503. Mientras la calibración no retorna, el programa
no atiende `ticks_pending`; por ello se observó un período máximo de D3 de
432.332 ms y `backlog_peak=432`.

### Semana 3 — Comparación de la línea base del C6 y el silicio  
**Requisitos verificados:** REQ-SAMP-01 y REQ-CTRL-01.

Aunque la guía está diseñada para el ESP32-S3, en este caso se utilizó un
ESP32-C6 Super Mini. Sin embargo, el objetivo de la práctica se mantiene:
realizar el port mediante devicetree y trasladar el muestreo a un hilo de
ejecución.

| Medición | Nucleo Lab 2 | C6 superloop | C6 + `sampling thread` |
|---|---:|---:|---:|
| Jitter máximo normal | 22,870 ms | 50,446 ms | 2 µs |
| Período máximo normal | 23,870 ms | 51,446 ms | 1,001 ms |
| Jitter con `calib` | 431,332 ms | 408,297 ms | 2 µs |
| Período máximo con `calib` | 432,332 ms | 409,297 ms | 1,001 ms |
| `backlog_peak` con `calib` | 432 ticks | 409 ticks | 0 ticks |
| `lat_peak_us` | — | — | 9 µs |
| Período máximo de control con `calib` | — | 416,317 ms | 420,004 ms |
| Duración de `calib` | 408,882 ms | 407,482 ms | 408,516 ms |

#### Evidencia del port

El port se realizó mediante
`firmware/superloop/boards/esp32c6_devkitc_hpcore.overlay`. El archivo define
los GPIO de la ESP32-C6, la entrada de flujo, la válvula, las señales de
instrumentación y la consola USB Serial/JTAG.

La aplicación se compiló, se grabó en la placa y respondió al comando `status`.

El primer commit de la adaptación a ESP32-C6 fue `8e72f6f`:

.../esp32c6_devkitc_hpcore.overlay | 12 +++++
firmware/superloop/src/main.c       | 37 ++++++++++++++--
2 files changed, 46 insertions(+), 3 deletions(-)

#### Comparación de silicios

Aunque la ESP32-C6 funciona a una frecuencia mayor que la Nucleo-L476RG, su
superloop tuvo mayor jitter máximo normal: 50,446 ms frente a 22,870 ms. La frecuencia de CPU no determina por sí sola el peor caso: la consola USB,
`printk`, la ejecución desde flash con caché y las tareas bloqueantes influyen
en el tiempo máximo observado.

La comparación es indicativa: la Nucleo se midió con analizador lógico y la C6
con instrumentación interna mediante `k_cycle_get_32()`.

#### Sampling frente a control durante `calib`

Durante `calib`, el hilo de muestreo mantuvo jitter máximo de 2 µs, período
máximo de 1,001 ms y `backlog_peak=0`; por ello cumple REQ-SAMP-01.

Control permaneció en el superloop y alcanzó un período máximo de 420,004 ms,
mayor que su deadline de 10 ms. Por tanto, REQ-CTRL-01 no se cumple durante
`calib`.

#### Estado compartido

| Variable | Escritores | Lectores |
|---|---|---|
| `pressure_mv` | Hilo de muestreo | Control, telemetría, pantalla y `status` |
| `estop` | Hilo de muestreo y comando `clear` | Control, telemetría, pantalla y `status` |
| `setpoint_mv` | Joystick y comando `set` | Control, telemetría, pantalla y `status` |

El programa funciona en esta prueba porque la C6 tiene un solo núcleo principal
y usa enteros alineados, pero en C todavía pueden existir carreras de datos.

### Semana 4 — Migración completa al kernel y comparación A/B  
**Requisitos verificados:** REQ-SAMP-01 y REQ-CTRL-01.

En esta semana se completó la migración del superloop a Zephyr. Las tareas se
organizaron por prioridad: `sampling_thread` (prioridad 2), `control_thread`
(3), `flow_wq` (5), `display_thread` (7), `telemetry_thread` (8) y
`console_thread` (9).

La ISR del temporizador publica las liberaciones de muestreo en `tick_q`.
Cada décima muestra entrega el semáforo `control_sem` para liberar control. La
ISR de flujo programa `task_flow_batch()` en una cola de trabajo privada. Cada
hilo bloquea mientras no tiene trabajo, por lo que no consume CPU esperando.

| Medición (ESP32-C6) | C6 superloop, Semana 3 | Predicción, kernel | Kernel, Semana 4 |
|---|---:|---:|---:|
| Jitter máximo de muestreo | 50,446 ms | ≤ 10 µs | 7 µs |
| Jitter máximo de muestreo con `calib` | 408,297 ms | ≤ 10 µs | 7 µs |
| Período máximo de control con `calib` | 416,317 ms | ≈ 10 ms | 10,005 ms |
| Latencia ISR → hilo (`lat_peak_us`) | — | ≤ 20 µs | 12 µs |
| Brecha interna de liberación a inicio de control | — | ≤ 20 µs | 15 µs |
| Uso máximo de pila de `control_tid` | — | < 1024 bytes | 236 bytes / 1024 bytes asignados |

La brecha de 15 µs se obtuvo mediante instrumentación interna entre la entrega
de `control_sem` y el inicio de `control_thread`. Es una aproximación al costo
de cambio de contexto; no equivale a una medición externa visible en GPIO.

Las mediciones se realizaron en la misma ESP32-C6 y bajo las mismas
condiciones: ejecución normal por al menos 30 segundos y ejecución del comando
`calib`. Debido a que no se contó con analizador lógico para la C6, los valores
se obtuvieron mediante instrumentación interna con `k_cycle_get_32()`.

Durante la condición normal, el kernel mantuvo `backlog_peak=0`,
`samp_jitter_peak_us=7` y `ctrl_period_peak_us=10005`. Durante `calib`, los
mismos máximos se conservaron: `backlog_peak=0`,
`samp_jitter_peak_us=7` y `ctrl_period_peak_us=10005`.

La migración elimina el bloqueo de aproximadamente 408 ms que producía el
superloop. Con el kernel, `calib` se ejecuta en el hilo de consola de menor
prioridad, mientras muestreo y control continúan ejecutándose cerca de sus
períodos nominales.

La evidencia muestra que el bloqueo dejó de causar incumplimientos de cientos
de milisegundos. Sin embargo, el período máximo de control fue 10,005 ms, es
decir, 5 µs superior al deadline estricto de 10 ms. Por tanto, la medición
demuestra una mejora sustancial, pero no constituye por sí sola una prueba
formal de cumplimiento estricto de REQ-CTRL-01.

#### Costo del cambio de contexto

Cada 10 muestras, `sampling_thread` libera `control_thread` mediante
`control_sem` y luego vuelve a bloquearse. La brecha máxima medida entre la
liberación y el inicio de control fue 15 µs.

Control se libera una vez cada 10 ms, es decir, 100 veces por segundo:

`100 liberaciones/s × 15 µs = 1.500 µs/s = 1,5 ms/s`.

Por tanto, el costo máximo estimado de estas transiciones es 1,5 ms por segundo
de ejecución, equivalente a aproximadamente 0,15 % de un segundo.

#### Marcas de uso máximo de pila

El comando `threads`, que ejecuta `thread_analyzer_print(0)`, produjo los
siguientes valores bajo ejecución con telemetría, consola, pantalla y `calib`.

| Hilo o cola de trabajo | Pila usada | Pila asignada | Uso |
|---|---:|---:|---:|
| `sampling_tid` | 252 bytes | 1536 bytes | 16 % |
| `control_tid` | 236 bytes | 1024 bytes | 23 % |
| `flow_wq` | 268 bytes | 1024 bytes | 26 % |
| `display_tid` | 220 bytes | 2048 bytes | 10 % |
| `telemetry_tid` | 660 bytes | 2048 bytes | 32 % |
| `console_tid` | 804 bytes | 2048 bytes | 39 % |

El hilo más cercano a su límite fue `console_tid`, con 804 de 2048 bytes
utilizados (39 %). Ninguna pila mostró riesgo de desbordamiento en esta prueba.

### Semana 5 — Trazado del planificador y preempción
**Requisitos verificados:** REQ-SAMP-01, REQ-CTRL-01 y REQ-CONS-01.

La traza CTF se realizó en la ESP32-C6 Super Mini mediante un búfer de RAM de
65.536 bytes, extraído con JTAG/GDB. La captura contenía 2.764 eventos, cinco
hilos visibles y una ventana de 3.136,906 ms. Se identificaron
`sampling_tid`, `console_tid`, `control_tid`, `display_tid` e `idle`.

| Medición | Valor obtenido | Contraste |
|---|---:|---|
| Cambio de contexto en la traza | 14 µs | `ctx_gap_peak_us` sin tracing: 15 µs |
| ISR → inicio instrumentado de muestreo | 73 µs | `lat_peak_us` sin tracing: 12 µs |
| CPU: `sampling_tid` | 56 % | — |
| CPU: `console_tid` | 13 % | — |
| CPU: `control_tid` | 6 % | — |
| CPU: `display_tid` | 0 % | — |
| CPU: `idle` | 23 % | — |
| Jitter máximo con tracing | 43 µs | Sin tracing: 7 µs |
| Sobrecarga de jitter | 36 µs | `43 - 7` |

#### Decisión de prioridad observada

La secuencia observada fue:

```text
ISR
→ console_tid ready
→ sampling_tid ready
→ sampling_tid running
→ control_tid ready
→ sampling_tid blocked
→ control_tid running
→ control_tid blocked
→ console_tid running
```
Aunque `console_tid` estaba listo, el planificador ejecutó primero
`sampling_tid` y después `control_tid`. Esto confirma que las prioridades del
kernel se respetaron y que la consola de menor prioridad fue aplazada.

#### Precio de observar el sistema

| Magnitud | Tracing activado | Tracing desactivado | Incremento |
|---|---:|---:|---:|
| `lat_peak_us` | 48 µs | 12 µs | +36 µs |
| `samp_jitter_peak_us` | 43 µs | 7 µs | +36 µs |
| `ctrl_period_peak_us` | 10.048 µs | 10.005 µs | +43 µs |
| `ctx_gap_peak_us` | 75 µs | 15 µs | +60 µs |

El tracing incrementó el jitter máximo de muestreo en 36 µs. Por ello CTF es
útil para explicar la secuencia del planificador, pero perturba los tiempos
medidos.

#### Alcance del búfer de trazado

El búfer CTF alcanzó aproximadamente `pos=65331` y `buffer_full=true`, frente
a una capacidad de 65.536 bytes. La captura cubrió aproximadamente 3,14 s;
los eventos posteriores dejaron de almacenarse.

### Semana 6 - Programación: la teoría, puesta a prueba
**Requisitos verificados:** REQ-CTRL-01, REQ-CALIB-01 y REQ-ESTOP-01.

#### Predicciones y resultados

| Medición | Predicción | Resultado observado |
|---|---|---|
| RM | τ2 incumple cerca de 7 ms | τ2: 7,068 ms; incumple |
| EDF | Ningún incumplimiento | `tau1_misses=0`, `tau2_misses=0` |
| Control sin contención | Espera cercana a 0 | 1 µs |
| Control con `k_sem` | El hilo medio retrasa a control | 13,086 ms |
| Control con `k_mutex` | Espera acotada por B | 3,056 ms |
| E-stop antes | Hasta 11 ms | 10,002 ms |
| E-stop después | Cierre en el mismo muestreo | 3 µs |

#### Task A — RM frente a EDF

Se implementó el conjunto de la Figura 4.13: τ1 con `C=2 ms`, `T=D=5 ms` y
τ2 con `C=4 ms`, `T=D=7 ms`.

`U=2/5+4/7=0,9714`

Con RM, τ2 incumplió su deadline; la primera respuesta registrada fue 7.068 µs
frente a un deadline de 7.000 µs. Con EDF no hubo incumplimientos observados.

#### Task B — Inversión de prioridad

| Régimen | Espera de control | Lectura |
|---|---:|---|
| Sin contención | 1 µs | El recurso estaba libre. |
| `k_sem` | 13,086 ms | Inversión de prioridad. |
| `k_mutex` con PI | 3,056 ms | El hilo bajo heredó la prioridad de control. |

La sección crítica medida con `k_mutex` fue `B = 3,046 ms`.

#### Task C — `calib` y e-stop

| Medición | Antes | Después |
|---|---:|---:|
| Duración de `calib` | 417,254 ms | 2.042,197 ms |
| CPU usada por `calib` | 414,884 ms | 3,001 ms |
| E-stop, máximo de ≥5 pruebas | 10,002 ms | 3 µs |

En la versión medida durante el Lab 6, REQ-ESTOP-01 cumple después de la
corrección: el máximo medido fue 3 µs, menor que el plazo de 5 ms.
En esa versión histórica, REQ-CALIB-01 aún no cumplía: `calib` duraba 2.042,197 ms y superaba el plazo de 1 s.

La ESP32-C6 usa `CONFIG_SYS_CLOCK_TICKS_PER_SEC=1000`; por ello
`k_usleep(400)` libera CPU pero se redondea a la granularidad temporal del
kernel y la calibración supera 1 s.

> **Limitación:** La evidencia se obtuvo con instrumentación interna basada en
> `k_cycle_get_32()` y consola. La guía pedía capturas de analizador lógico,
> pero no se contó con ese instrumento para la ESP32-C6.

#### Predicciones y resultados del Lab 6

| Medición | Predicción | Valor obtenido | Referencia / lectura |
|---|---:|---:|---|
| Fig. 4.13 bajo RM: ¿quién falla y cuándo? | `τ2` falla en 7 ms | `τ2` tardó 7.068 µs y acumuló fallos | RM da prioridad fija a `τ1`; `τ2` supera su deadline de 7 ms |
| Fig. 4.13 en EDF: fallos | Ninguno | `τ1_misses=0`, `τ2_misses=0` | EDF ejecuta primero el deadline más próximo |
| R máximo de control, sin bloqueo | 17 µs | 17 µs según RTA | Cumple deadline de 10.000 µs |
| R máximo de control con `k_sem` | Mayor que 10.000 µs; no cumple | 13.259 µs según RTA; espera medida: 13.086 µs | Existe inversión de prioridad |
| R máximo de control con `k_mutex` | Menor que 10.000 µs; cumple | 3.099 µs según RTA; espera medida: 3.056 µs | El mutex aplica herencia de prioridad |
| `B`: sección crítica más larga del hilo bajo | Cerca de 3.000 µs | 3.046 µs | Tiempo que el hilo bajo sostuvo el recurso |
| `calib`: CPU / duración antes de la reparación | CPU y duración cercanas a 400 ms | 414,884 ms / 417,254 ms | La espera activa ocupa el procesador |
| `calib`: CPU / duración después de la reparación | CPU baja; duración total mayor | 3,001 ms / 2.042,197 ms | `k_usleep()` libera CPU, pero alarga el comando |
| E-stop: detección → válvula baja, antes / después | Antes ≈ 11 ms; después menor que 5 ms | 10,002 ms / 3 µs | Antes no cumple; después sí cumple `REQ-ESTOP-01` |

### Proyecto final — Evidencia de integración del nodo

**Plataforma:** ESP32-C6 Super Mini con Zephyr. La guía de referencia usa
ESP32-S3; esta implementación es un port a C6 y conserva las prioridades y
requisitos temporales del nodo.

| Prueba final | Resultado medido | Veredicto |
|---|---|---|
| Operación normal después de convertir el estado compartido a atómicos | `backlog_peak=0`, jitter de muestreo = 5 µs, período máximo de control = 10.003 µs | REQ-SAMP-01 cumple; el período máximo de control fue 10.003 µs, 3 µs por encima del límite estricto de 10 ms. |
| Consola → control atómico | `set 1800` produjo `p=1804 mV`, `sp=1800 mV`, `duty=54 %` y `backlog_peak=0` | El cambio de setpoint entre hilos funciona. |
| `calib` en hilo de baja prioridad | Duración = 415.649 µs; CPU = 414.087 µs; `backlog_peak=0`; jitter = 7 µs | Cumple REQ-CALIB-01 (< 1 s) sin bloquear muestreo ni control. |
| Fallo de sensor inyectado | `sensor_fault=1`, `estop=1`, `duty=0 %`, cierre máximo = 4 µs, `backlog_peak=0` | Cumple REQ-SENS-FAULT-01 (< 5 ms). |
| Recuperación de fallo de sensor | `sensor reset`, luego `clear`: `sensor_fault=0`, `estop=0`, `p=1499 mV`, `duty=46 %` | La recuperación requiere una acción explícita del operador. |
| Watchdog | `watchdog test` produjo `TG0_WDT_HPSYS`; el reinicio informó `SPI Flash Size: 4MB` y `watchdog armed: 100 ms` | Se verificó reinicio por watchdog y configuración de 4 MB. |
| Pilas tras la integración | `sampling_tid`: 268/1536 (17 %); `control_tid`: 268/1024 (26 %); `calib_tid`: 548/1024 (53 %); `idle`: 228/512 (44 %) | Sin pila cercana al agotamiento. |

#### Capturas de operación y calibración

![Figura 1 — Operación normal del controlador.](evidencias/01_operacion_normal.png)

**Figura 1. Operación normal.** Después de reiniciar las estadísticas temporales, el sistema mantuvo una presión de `1513 mV` alrededor del setpoint de `1500 mV`, con `duty=44 %`, `estop=0`, `sensor_fault=0` y `backlog_peak=0`. El jitter máximo de muestreo fue de `7 µs`. El período máximo de control fue de `10.005 µs`; este valor quedó `5 µs` por encima del deadline estricto de `10.000 µs`, por lo que la captura evidencia operación estable, pero no demuestra cumplimiento estricto de REQ-CTRL-01.

---

![Figura 2 — Calibración ejecutada en calib_tid.](evidencias/02_calibracion.png)

**Figura 2. Calibración en hilo de baja prioridad.** El comando `calib` finalizó en `415.649 µs` (`415,649 ms`) y consumió `414.087 µs` de CPU. Durante la ejecución se mantuvieron `backlog_peak=0` y jitter de muestreo de `7 µs`. Por tanto, REQ-CALIB-01 cumple: la calibración finaliza antes de `1 s` sin bloquear las tareas críticas.

---

![Figura 3 — Uso de pila y CPU de los hilos.](evidencias/06_hilos_pila.png)

**Figura 3. Análisis de hilos.** Se observaron los siguientes usos de pila: `sampling_tid=268/1536 bytes (17 %)`, `control_tid=268/1024 bytes (26 %)`, `console_tid=852/2048 bytes (41 %)`, `sysworkq=272/512 bytes (53 %)`, `idle=228/512 bytes (44 %)` e `ISR0=260/512 bytes (50 %)`. Ninguna pila alcanzó una condición cercana al agotamiento. La captura fue tomada después de reiniciar la placa, por lo que el uso mostrado de `calib_tid` no representa necesariamente su máximo durante una calibración.

#### Estado compartido

`pressure_mv`, `setpoint_mv`, `duty_pct`, `integral_mv` y `estop` se
convirtieron a `atomic_t`. Así, las lecturas y escrituras entre muestreo,
control, consola, telemetría y pantalla no introducen carreras de datos de C.
No se usó un mutex en el camino de muestreo o e-stop, por lo que la seguridad
no queda esperando un recurso bloqueado.

#### Observación sobre el watchdog

La prueba verifica que el watchdog reinicia el MCU cuando `control_thread`
deja de alimentarlo. El timeout configurado es 100 ms. La prueba de consola
primero ordena la válvula cerrada y luego deja expirar el watchdog; por tanto,
la evidencia demuestra la ruta de software y el reinicio. La garantía de que
una válvula física quede cerrada ante pérdida total de alimentación requiere
una válvula normalmente cerrada o una etapa de salida fail-safe, como se
declara en ADR-006.

## 4. Análisis de planificabilidad

### Tareas adicionales de Daniela

Para el análisis se usaron dos tareas de Buttazzo, Tabla 4.3, como los dos
sensores adicionales de Daniela. Las unidades son milisegundos.

| Tarea | `C_i` | `T_i` | `D_i` |
|---|---:|---:|---:|
| Sensor Daniela A (`τ1`) | 1 ms | 4 ms | 3 ms |
| Sensor Daniela B (`τ2`) | 1 ms | 5 ms | 4 ms |

### Utilización

| Tarea | `C_i` | `T_i` | `C_i/T_i` |
|---|---:|---:|---:|
| Muestreo | 12 µs | 1.000 µs | 0,012 |
| Sensor Daniela A | 1.000 µs | 4.000 µs | 0,250 |
| Sensor Daniela B | 1.000 µs | 5.000 µs | 0,200 |
| Control | 5 µs | 10.000 µs | 0,0005 |
| Telemetría | 165 µs | 1.000.000 µs | 0,000165 |

`U = 0,462665 = 46,2665 %`

Para cinco tareas, el límite de Liu-Layland es:

`U_LL = 5 × (2^(1/5) − 1) = 0,743492`

Como:

`U = 0,462665 < U_LL = 0,743492`

el conjunto queda garantizado bajo planificación RM.

El test hiperbólico también cumple:

`(1,012) × (1,25) × (1,2) × (1,0005) × (1,000165) = 1,519010 ≤ 2`

### RTA con bloqueo

Con `B_control = 3,046 ms`, medido usando `k_mutex`, el análisis de tiempo
de respuesta obtiene:

| Tarea | R calculado | Deadline | Resultado |
|---|---:|---:|---|
| Muestreo | 12 µs | 1.000 µs | Cumple |
| Sensor Daniela A | 1.024 µs | 3.000 µs | Cumple |
| Sensor Daniela B | 2.036 µs | 4.000 µs | Cumple |
| Control | 7.147 µs | 10.000 µs | Cumple |
| Telemetría | 2.206 µs | 1.000.000 µs | Cumple |

Con `k_sem`, el bloqueo observado fue de **13,086 ms**, por lo que control no
cumplió su deadline de 10 ms. Con `k_mutex`, la herencia de prioridad permite
acotar el bloqueo y control cumple su deadline.

### Verificación de REQ-ESTOP-01 y REQ-CALIB-01

Antes de ADR-005, el e-stop era detectado durante el muestreo, pero la válvula
se cerraba posteriormente desde la tarea de control. Por ello, la peor espera
estimada era:

`tiempo e-stop ≤ período de control + período de muestreo`

`tiempo e-stop ≤ 10 ms + 1 ms = 11 ms`

La medición previa fue de **10,002 ms**, por lo que no cumplía
`REQ-ESTOP-01`, cuyo límite es cerrar la válvula en máximo **5 ms**.

Después de ADR-005, la válvula se cierra directamente cuando el hilo de
muestreo detecta la condición de e-stop. Por ello, el retraso queda limitado
por la duración del propio muestreo:

`tiempo e-stop ≤ C_muestreo = 12 µs < 5 ms`

La medición posterior fue de **3 µs**, por lo que `REQ-ESTOP-01` sí se cumple.

Con las dos tareas de Daniela, la utilización total es:

`U = 0,462665 = 46,2665 %`

Por tanto, el tiempo de CPU disponible por segundo es:

`(1 − 0,462665) × 1 s = 0,537335 s = 537,335 ms de CPU por segundo`

La versión final de `calib` usa espera activa dentro de `calib_tid`, que tiene
prioridad baja. Consumió **406,550 ms de CPU** y su duración total fue de
**407,988 ms**. Bajo el supuesto de máximo una calibración por segundo, cabe
dentro del presupuesto disponible de 537,335 ms de CPU por segundo.

Por tanto, `REQ-CALIB-01` cumple en la versión final: 407,988 ms < 1 s, y
`backlog_peak=0` confirma que muestreo y control siguieron siendo atendidos.

## 5. Seguridad funcional (proyecto final)

### Estado seguro declarado

El estado seguro del nodo es **válvula cerrada**: `duty_pct=0` y GPIO de
válvula en bajo. Durante el arranque, la salida se inicializa inactiva. El
e-stop y un fallo de sensor llevan el sistema a ese estado desde el hilo de
muestreo; el watchdog cubre el caso en que el hilo de control deje de ejecutar.

| Caso | Evidencia final | Estado |
|---|---|---|
| Sobrepresión / e-stop | Cierre máximo medido: 3 µs, frente a deadline de 5 ms | REQ-ESTOP-01 cumple |
| Fallo de sensor inyectado | `sensor_fault=1`, `estop=1`, `duty=0 %`; cierre máximo de 4 µs | REQ-SENS-FAULT-01 cumple |
| Fallo del hilo de control | `watchdog test` produjo `TG0_WDT_HPSYS`; el nuevo arranque informó `watchdog armed: 100 ms` | Reinicio por watchdog verificado |
| Arranque | El firmware informó `SPI Flash Size: 4MB` y configuró la válvula inicialmente inactiva | Configuración de plataforma verificada |

#### Evidencia experimental del estado seguro

![Figura 4 — Fallo de sensor inyectado.](evidencias/03_fallo_sensor.png)

**Figura 4. Fallo de sensor inyectado.** Después del comando `sensor test`, el sistema informó `sensor_fault=1`, fijó la presión reportada en `0 mV`, activó `estop=1` y cerró la válvula con `duty=0 %`. El reporte indicó `estop_trials=1` y `estop_to_valve_peak_us=4`. Como `4 µs < 5 ms`, REQ-SENS-FAULT-01 cumple. La captura también conserva `backlog_peak=0`.

---

![Figura 5 — E-stop por sobrepresión.](evidencias/04_estop.png)

**Figura 5. E-stop por sobrepresión.** Con setpoint de `3300 mV`, el sistema quedó en `estop=1`, mantuvo `duty=0 %` y reportó `sensor_fault=0`; por tanto, la condición corresponde a sobrepresión y no a una inyección de fallo de sensor. El reporte indicó `estop_trials=1` y `estop_to_valve_peak_us=3`. Como `3 µs < 5 ms`, REQ-ESTOP-01 cumple.

---

![Figura 6 — Reinicio provocado por el watchdog.](evidencias/05_watchdog.png)

**Figura 6. Prueba de watchdog.** El firmware informó primero `watchdog test: valve closed; reset expected in <= 100 ms`. Posteriormente, el arranque mostró `rst:0x7 (TG0_WDT_HPSYS)` y `PRO CPU has been reset by WDT`, seguido de `watchdog armed: 100 ms`. La captura verifica que el watchdog provoca el reinicio y que queda armado después del arranque. La prueba valida la configuración de `100 ms`; no mide externamente el instante exacto de expiración.

### Límite de la evidencia

La prueba del watchdog verifica la detección del bloqueo, el reinicio del MCU y
la inicialización segura de la salida. La orden de cierre de válvula se emite
antes de detener la alimentación del watchdog. Para garantizar que una válvula
física se cierre ante una pérdida total de energía, el hardware final deberá
usar una válvula normalmente cerrada o una etapa de potencia fail-safe con
pull-down. Esa prueba física queda pendiente.

### Estado de REQ-CALIB-01

REQ-CALIB-01 cumple en la versión final. La calibración tardó 407.988 µs
(≈407,988 ms), menor que 1 s, y consumió 406.550 µs de CPU. El costo de esta
decisión es mayor uso de CPU; por ello el análisis asume como máximo una
calibración solicitada por segundo.

### Simulador interactivo

Como apoyo a la demostración del proyecto se desarrolló una interfaz web interactiva disponible en [SoilSense Control — Simulador](https://mariana-zy.github.io/4101137-real-time-systems/). La interfaz permite visualizar la operación normal del control de presión y simular los escenarios de calibración, sobrepresión/e-stop, lectura inválida de presión y expiración del watchdog. Los valores presentados en cada caso se basan en la evidencia medida en la ESP32-C6 y documentada en este RET; por tanto, la interfaz es un recurso de explicación y demostración, no un sustituto de las pruebas físicas ni de las capturas de consola.

El simulador concentra los escenarios funcionales y de seguridad del proyecto final; el RET conserva la evidencia experimental y los cálculos completos. 


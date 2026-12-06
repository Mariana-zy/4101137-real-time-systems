/*
 * SoilSense Control — the provided superloop.
 * One main loop + ISRs. No scheduler. You run, read, and measure this in week 2.
 *
 * The node's tasks (PROJECT_SCENARIO.md):
 *   sampling  (hard, 1 kHz)  — pressure ADC, e-stop check, valve PWM phase
 *   control   (hard, 10 ms)  — PI loop -> valve duty
 *   console   (firm)         — UART commands (help/status/joy/set/clear/calib)
 *   telemetry (soft, 1 Hz)   — CSV line over the console UART
 *   flow ISR  (hard)         — pulse counting on the flow input pin
 *
 * Every task raises its instrumentation GPIO on entry and drops it on exit:
 * the logic analyzer sees exactly who ran and for how long.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include <zephyr/sys/printk.h>
#include <zephyr/debug/thread_analyzer.h>
#ifdef CONFIG_CHARACTER_FRAMEBUFFER
#include <zephyr/drivers/display.h>
#include <zephyr/display/cfb.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAMPLE_PERIOD_US 1000  /* sampling: 1 kHz */
#define CONTROL_EVERY    10    /* control runs every 10th sample -> 10 ms */
#define TELEMETRY_MS     1000
#define PWM_STEPS        20    /* software PWM on the valve LED: 1 kHz / 20 = 50 Hz */
#define FLOW_BATCH       100   /* pulses accumulated before the batch math runs */
#define ESTOP_MV         3000  /* overpressure threshold */
#define CALIB_ROUNDS     1000  /* `calib` command: rounds of read + settle */
#define DISPLAY_MS       500   /* HMI refresh period */
#define ESTOP_HOLD       50    /* joystick-down samples (at 50 Hz) = 1 s hold */

/* ---- Hardware (all optional: missing DT nodes degrade to a synthetic rig) -- */

#define INSTR(node) GPIO_DT_SPEC_GET_OR(DT_NODELABEL(node), gpios, {0})
static const struct gpio_dt_spec instr_samp = INSTR(instr_samp);
static const struct gpio_dt_spec instr_ctrl = INSTR(instr_ctrl);
static const struct gpio_dt_spec instr_cons = INSTR(instr_cons);
static const struct gpio_dt_spec instr_tele = INSTR(instr_tele);
static const struct gpio_dt_spec instr_flow = INSTR(instr_flow);
static const struct gpio_dt_spec instr_disp = INSTR(instr_disp);
static const struct gpio_dt_spec valve_led =
	GPIO_DT_SPEC_GET_OR(DT_ALIAS(led0), gpios, {0});
static const struct gpio_dt_spec flow_pulse =
	GPIO_DT_SPEC_GET_OR(DT_NODELABEL(flow_pulse), gpios, {0});

#define WATCHDOG_TIMEOUT_MS 100U

static const struct device *const watchdog =
    DEVICE_DT_GET(DT_ALIAS(watchdog0));

static int watchdog_channel_id = -1;
static atomic_t watchdog_test_stop_feed;

#if DT_NODE_EXISTS(DT_PATH(zephyr_user)) && \
	DT_NODE_HAS_PROP(DT_PATH(zephyr_user), io_channels)
#define HAS_ADC 1
static const struct adc_dt_spec adc_joy =
	ADC_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), 0);
static const struct adc_dt_spec adc_pressure =
	ADC_DT_SPEC_GET_BY_IDX(DT_PATH(zephyr_user), 1);
#endif

#if DT_HAS_CHOSEN(zephyr_console)
static const struct device *const console_uart =
	DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
#endif

#ifdef CONFIG_CHARACTER_FRAMEBUFFER
static const struct device *const disp = DEVICE_DT_GET_ANY(solomon_ssd1306);
#endif

static inline void instr_set(const struct gpio_dt_spec *p, int v)
{

/* TASK 1 — */
if (p->port) {
    gpio_pin_set_dt(p, v);
}
}

/* ---- ISR side ------------------------------------------------------------- */

/* Sampling tick: the ISR only raises a flag; the loop discovers it whenever it
 * next comes around. If the loop was busy, ticks pile up here. */
K_MSGQ_DEFINE(tick_q, sizeof(uint32_t), 8, 4);

static atomic_t backlog_peak;
static atomic_t lat_peak_us;
static atomic_t sample_jitter_peak_us;
static atomic_t control_period_peak_us;
static atomic_t ctx_gap_peak_us;
static atomic_t control_release_cycle;
static atomic_t actuator_jitter_max_ms;
static atomic_t control_error_peak_mv;
static atomic_t control_error_sum_mv;
static atomic_t control_error_samples;
static uint32_t jitter_rng = 0x6d2b79f5U;
static atomic_t estop_detect_cycle;
static atomic_t estop_to_valve_peak_us;
static atomic_t estop_trials;
static atomic_t calib_duration_us;
static atomic_t calib_cpu_us;

/* Rango físico válido de la lectura de presión. */
#define PRESSURE_MIN_MV    0
#define PRESSURE_MAX_MV    3300
#define PRESSURE_FAULT_MV  (-10000)

/* Falla enclavada y señal de inyección para la prueba controlada. */
static atomic_t sensor_fault;
static atomic_t pressure_fault_injected;

K_SEM_DEFINE(calib_sem, 0, 1);
static atomic_t calib_running;

static void update_peak(atomic_t *peak, atomic_val_t value)
{
	if (value > atomic_get(peak)) {
		atomic_set(peak, value);
	}
}

static uint32_t jitter_delay_ms(uint32_t max_ms)
{
	if (max_ms == 0U) {
		return 0U;
	}

	jitter_rng ^= jitter_rng << 13;
	jitter_rng ^= jitter_rng >> 17;
	jitter_rng ^= jitter_rng << 5;

	return jitter_rng % (max_ms + 1U);
}

static void reset_jitter_metrics(void)
{
	atomic_set(&control_error_peak_mv, 0);
	atomic_set(&control_error_sum_mv, 0);
	atomic_set(&control_error_samples, 0);
}

static void print_jitter_report(void)
{
	atomic_val_t samples = atomic_get(&control_error_samples);
	atomic_val_t sum = atomic_get(&control_error_sum_mv);
	atomic_val_t mean = samples > 0 ? sum / samples : 0;

	printk("jitter_max_ms=%ld error_peak_mv=%ld "
	       "error_mean_mv=%ld samples=%ld\n",
	       (long)atomic_get(&actuator_jitter_max_ms),
	       (long)atomic_get(&control_error_peak_mv),
	       (long)mean,
	       (long)samples);
}

K_SEM_DEFINE(control_sem, 0, 1);

static void tick_isr(struct k_timer *t)
{
	uint32_t released = k_cycle_get_32();

	k_msgq_put(&tick_q, &released, K_NO_WAIT);

	atomic_val_t backlog = k_msgq_num_used_get(&tick_q);

	if (backlog > atomic_get(&backlog_peak)) {
		atomic_set(&backlog_peak, backlog);
	}
}

K_TIMER_DEFINE(tick_timer, tick_isr, NULL);

/* Flow pulses: counted in the ISR, processed in the loop in batches. */
static atomic_t flow_pulses;
static struct gpio_callback flow_cb;

K_THREAD_STACK_DEFINE(flow_wq_stack, 1024);

static struct k_work_q flow_wq;
static struct k_work flow_work;

static void flow_work_fn(struct k_work *work);

static void flow_isr(const struct device *dev, struct gpio_callback *cb,
		     uint32_t pins)
{
	if (atomic_inc(&flow_pulses) + 1 >= FLOW_BATCH) {
		k_work_submit_to_queue(&flow_wq, &flow_work);
	}
}

/* ---- State ---------------------------------------------------------------- */

static atomic_t setpoint_mv = ATOMIC_INIT(1500);
static atomic_t pressure_mv;
static atomic_t duty_pct;
static atomic_t integral_mv;
static atomic_t estop;
static int joystick_mv = -1;
static float flow_lpm;        /* batch math result (float on purpose: no FPU) */
static uint32_t flow_batches;

enum page { PAGE_DASH, PAGE_FLOW, PAGE_HEALTH, PAGE_COUNT };
static int page;
static bool page_dirty = true;

/* ---- Inputs: ADC when the board wires it, a synthetic plant when not ------ */

#if HAS_ADC
static int adc_read_mv(const struct adc_dt_spec *spec)
{
	int16_t raw;
	struct adc_sequence seq = { .buffer = &raw, .buffer_size = sizeof(raw) };
	int32_t mv;

	adc_sequence_init_dt(spec, &seq);
	if (adc_read_dt(spec, &seq) < 0) {
		return -1;
	}
	mv = raw;
	adc_raw_to_millivolts_dt(spec, &mv);
	return mv;
}
#endif

/* Without a pot on the pressure channel (or on native_sim) the plant is
 * simulated: pressure drifts toward what the valve commands. */
static int plant_mv(void)
{
	static int mv = 1200;

	int duty = (int)atomic_get(&duty_pct);

        mv += (duty * 33 - mv) / 64;
	mv += (int)(k_cycle_get_32() % 7) - 3;
	return mv;
}

static int read_pressure_mv(void)
{
        if (atomic_get(&pressure_fault_injected) != 0) {
                return PRESSURE_FAULT_MV;
        }

#if HAS_ADC
        int mv = adc_read_mv(&adc_pressure);

        if (mv >= PRESSURE_MIN_MV && mv <= PRESSURE_MAX_MV) {
                return mv;
        }

        /* Error del ADC o valor fuera del rango físico: estado inseguro. */
        return PRESSURE_FAULT_MV;
#else
        /* En la planta simulada no hay ADC físico que pueda fallar. */
        return plant_mv();
#endif
}

static int read_joystick_mv(void)
{
#if HAS_ADC
	return adc_read_mv(&adc_joy);
#else
	return -1;
#endif
}

/* ---- Tasks ---------------------------------------------------------------- */

/* Joystick bands, single-ADC resistor ladder. Calibrate with `joy`. */
enum joy { JOY_NONE, JOY_UP, JOY_DOWN, JOY_LEFT, JOY_RIGHT, JOY_SEL };

static enum joy joy_decode(int mv)
{
	if (mv < 0) return JOY_NONE;
	if (mv < 300) return JOY_SEL;
	if (mv < 900) return JOY_DOWN;
	if (mv < 1600) return JOY_RIGHT;
	if (mv < 2300) return JOY_LEFT;
	if (mv < 3000) return JOY_UP;
	return JOY_NONE;
}

/* Joystick UX, sampled at 50 Hz: left/right turn HMI pages, up/down move the
 * setpoint on the dashboard, down *held* ~1 s is the e-stop, center clears it. */

static void joystick_update(void)
{
        static enum joy prev = JOY_NONE;
        static int down_held;

        joystick_mv = read_joystick_mv();
        enum joy j = joy_decode(joystick_mv);

        if (j == JOY_DOWN) {
                if (++down_held == ESTOP_HOLD) {
                        atomic_set(&estop, 1);
                        atomic_set(&duty_pct, 0);
                        atomic_set(&estop_detect_cycle,
                                   (atomic_val_t)k_cycle_get_32());
                        page_dirty = true;
                }
        } else {
                down_held = 0;
        }

        switch (j) {
        case JOY_UP: {
                int sp = (int)atomic_get(&setpoint_mv);

                if (page == PAGE_DASH) {
                        atomic_set(&setpoint_mv,
                                   CLAMP(sp + 10, 0, 3300));
                        page_dirty = true;
                }
                break;
        }

        case JOY_DOWN: {
                int sp = (int)atomic_get(&setpoint_mv);

                if (page == PAGE_DASH && j != prev) {
                        atomic_set(&setpoint_mv,
                                   CLAMP(sp - 10, 0, 3300));
                        page_dirty = true;
                }
                break;
        }

        case JOY_LEFT:
                if (j != prev) {
                        page = (page + PAGE_COUNT - 1) % PAGE_COUNT;
                        page_dirty = true;
                }
                break;

        case JOY_RIGHT:
                if (j != prev) {
                        page = (page + 1) % PAGE_COUNT;
                        page_dirty = true;
                }
                break;

        case JOY_SEL:
                if (atomic_get(&sensor_fault) == 0) {
                        atomic_set(&estop, 0);
                        atomic_set(&integral_mv, 0);
                        atomic_set(&estop_detect_cycle, 0);
                }
                page_dirty = true;
                break;

        default:
                break;
        }

        prev = j;
}

static void task_sampling(void)
{
        static int pwm_phase;
        static int joy_div;
        int sample_mv;

        instr_set(&instr_samp, 1);

        sample_mv = read_pressure_mv();

        if (sample_mv == PRESSURE_FAULT_MV) {
                atomic_set(&pressure_mv, PRESSURE_MIN_MV);
                atomic_set(&sensor_fault, 1);

                if (atomic_get(&estop) == 0) {
                        atomic_set(&estop, 1);
                        atomic_set(&duty_pct, 0);
                        atomic_set(&estop_detect_cycle,
                                   (atomic_val_t)k_cycle_get_32());
                }
        } else {
                atomic_set(&pressure_mv, sample_mv);

                if (sample_mv > ESTOP_MV &&
                    atomic_get(&estop) == 0) {
                        atomic_set(&estop, 1);
                        atomic_set(&duty_pct, 0);
                        atomic_set(&estop_detect_cycle,
                                   (atomic_val_t)k_cycle_get_32());
                }
        }

        if (++joy_div >= 20) {
                joy_div = 0;
                joystick_update();
        }

        pwm_phase = (pwm_phase + 1) % PWM_STEPS;
        if (valve_led.port) {
                int duty = (int)atomic_get(&duty_pct);
                bool valve_high =
                        pwm_phase < (duty * PWM_STEPS) / 100;

                gpio_pin_set_dt(&valve_led, valve_high);

                if (atomic_get(&estop) != 0 &&
                    duty == 0 && !valve_high) {
                        atomic_val_t detected =
                                atomic_get(&estop_detect_cycle);

                        if (detected != 0) {
                                uint32_t delay_us =
                                        k_cyc_to_us_floor32(
                                                k_cycle_get_32() -
                                                (uint32_t)detected);

                                if (atomic_cas(&estop_detect_cycle,
                                               detected, 0)) {
                                        update_peak(&estop_to_valve_peak_us,
                                                    (atomic_val_t)delay_us);
                                        atomic_inc(&estop_trials);
                                }
                        }
                }
        }

        instr_set(&instr_samp, 0);
}

static void task_control(void)
{
        int error;
        int abs_error;
        int integral;
        int next_duty;
        int sp;
        int pressure;
        uint32_t max_delay_ms;

        instr_set(&instr_ctrl, 1);

        if (atomic_get(&estop) != 0) {
                atomic_set(&duty_pct, 0);
        } else {
                sp = (int)atomic_get(&setpoint_mv);
                pressure = (int)atomic_get(&pressure_mv);
                error = sp - pressure;
                abs_error = error < 0 ? -error : error;

                update_peak(&control_error_peak_mv, abs_error);
                atomic_add(&control_error_sum_mv, abs_error);
                atomic_inc(&control_error_samples);

                integral = (int)atomic_get(&integral_mv);
                integral += error / 8;
                integral = CLAMP(integral, -2000, 2000);
                atomic_set(&integral_mv, integral);

                next_duty = CLAMP((error + integral) / 20, 0, 100);

                max_delay_ms =
                        (uint32_t)atomic_get(&actuator_jitter_max_ms);
                k_msleep(jitter_delay_ms(max_delay_ms));

                if (atomic_get(&estop) == 0) {
                        atomic_set(&duty_pct, next_duty);
                } else {
                        atomic_set(&duty_pct, 0);
                }
        }

        instr_set(&instr_ctrl, 0);
}

/* Every FLOW_BATCH pulses: convert the accumulated count to L/min and smooth
 * it. Float math, in the middle of the loop, on a core without an FPU. */
static void task_flow_batch(void)
{
	if (atomic_get(&flow_pulses) < FLOW_BATCH) {
		return;
	}
	instr_set(&instr_flow, 1);

	float pulses = (float)atomic_clear(&flow_pulses);
	float lpm = pulses / 5880.0f * 60.0f; /* YF-S401: 5880 pulses/L */

	for (int i = 0; i < 50; i++) {
		flow_lpm = flow_lpm * 0.9f + lpm * 0.1f;
	}
	flow_batches++;

	instr_set(&instr_flow, 0);
}

static void flow_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	task_flow_batch();
}

static void task_telemetry(void)
{
	static int64_t next_ms;
	char line[96];

	if (k_uptime_get() < next_ms) {
		return;
	}
	next_ms += TELEMETRY_MS;
	instr_set(&instr_tele, 1);

	snprintf(line, sizeof(line),
		 "t=%u p_mv=%d sp_mv=%d duty=%d flow_x100=%d estop=%d backlog=%ld",
		 (unsigned int)k_uptime_get(),
                 (int)atomic_get(&pressure_mv),
                 (int)atomic_get(&setpoint_mv),
                 (int)atomic_get(&duty_pct),
                 (int)(flow_lpm * 100.0f),
                 (int)atomic_get(&estop),
		 (long)atomic_get(&backlog_peak));
	printk("%s\n", line); /* polled UART: ~7 ms of blocking at 115200 */

	instr_set(&instr_tele, 0);
}

#define TELEMETRY_PRIO  8
#define TELEMETRY_STACK 2048

static void telemetry_thread(void *p1, void *p2, void *p3)
{
	int64_t next = k_uptime_get() + TELEMETRY_MS;

	while (1) {
		k_sleep(K_TIMEOUT_ABS_MS(next));
		task_telemetry();
		next += TELEMETRY_MS;
	}
}

K_THREAD_DEFINE(telemetry_tid, TELEMETRY_STACK, telemetry_thread,
		NULL, NULL, NULL, TELEMETRY_PRIO, 0, 0);

/* ---- Display (soft "HMI"): SSD1306 pages, redrawn whole ------------------- */

#ifdef CONFIG_CHARACTER_FRAMEBUFFER
static void task_display(void)
{
	static int64_t next_ms;
	static bool ready;
	char line[24];

	if (disp == NULL) {
		return;
	}
	if (!ready) {
		if (!device_is_ready(disp) || cfb_framebuffer_init(disp) != 0) {
			return;
		}
		display_blanking_off(disp);
		ready = true;
	}
	if (!page_dirty && k_uptime_get() < next_ms) {
		return;
	}
	next_ms = k_uptime_get() + DISPLAY_MS;
	page_dirty = false;

	instr_set(&instr_disp, 1);
	cfb_framebuffer_clear(disp, false);
	switch (page) {
	case PAGE_DASH:
		snprintf(line, sizeof(line), "P %4d>%4dmV",
                         (int)atomic_get(&pressure_mv),
                         (int)atomic_get(&setpoint_mv));
		cfb_print(disp, line, 0, 0);
		snprintf(line, sizeof(line), "duty %3d%% %s",
                         (int)atomic_get(&duty_pct),
                         atomic_get(&estop) != 0 ? "ESTOP" : "");
		cfb_print(disp, line, 0, 16);
		cfb_print(disp, "1/3 dash", 0, 48);
		break;
	case PAGE_FLOW:
		snprintf(line, sizeof(line), "flow %d.%02d L/m",
			 (int)flow_lpm, (int)(flow_lpm * 100.0f) % 100);
		cfb_print(disp, line, 0, 0);
		snprintf(line, sizeof(line), "batches %u", flow_batches);
		cfb_print(disp, line, 0, 16);
		cfb_print(disp, "2/3 flow", 0, 48);
		break;
	case PAGE_HEALTH:
		snprintf(line, sizeof(line), "up %us",
			 (unsigned int)(k_uptime_get() / 1000));
		cfb_print(disp, line, 0, 0);
		snprintf(line, sizeof(line), "backlog pk %ld",
			 (long)atomic_get(&backlog_peak));
		cfb_print(disp, line, 0, 16);
		cfb_print(disp, "3/3 health", 0, 48);
		break;
	}
	/* the whole 1 KB frame goes over I2C here, char by char: blocking */
	cfb_framebuffer_finalize(disp);
	instr_set(&instr_disp, 0);
}
#else
static void task_display(void)
{
}
#endif

#define DISPLAY_PRIO  7
#define DISPLAY_STACK 2048

static void display_thread(void *p1, void *p2, void *p3)
{
	while (1) {
		task_display();
		k_msleep(50);
	}
}

K_THREAD_DEFINE(display_tid, DISPLAY_STACK, display_thread,
		NULL, NULL, NULL, DISPLAY_PRIO, 0, 0);

/* ---- Console (firm): poll chars, run a full command synchronously --------- */

#define CALIB_PRIO  10
#define CALIB_STACK 1024

static void cmd_calib(void)
{
    if (!atomic_cas(&calib_running, 0, 1)) {
        printk("calibration already running\n");
        return;
    }

    printk("calibration started\n");
    k_sem_give(&calib_sem);
}

static void calib_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (1) {
        uint32_t start_cycle;
        uint32_t cpu_us = 0;

        k_sem_take(&calib_sem, K_FOREVER);

        start_cycle = k_cycle_get_32();

                for (int i = 0; i < CALIB_ROUNDS; i++) {
                uint32_t work_start = k_cycle_get_32();

                (void)read_pressure_mv();

                /*
                 * Espera activa de 400 us. calib_tid tiene prioridad baja,
                 * por lo que sampling_tid y control_tid pueden interrumpirlo.
                 * Se mide como carga activa de la calibración.
                 */
                k_busy_wait(400);

                cpu_us += k_cyc_to_us_floor32(
                        k_cycle_get_32() - work_start);
        }

        uint32_t duration_us =
            k_cyc_to_us_floor32(k_cycle_get_32() - start_cycle);

        atomic_set(&calib_duration_us, (atomic_val_t)duration_us);
        atomic_set(&calib_cpu_us, (atomic_val_t)cpu_us);
        atomic_set(&calib_running, 0);

        printk("calibration complete duration_us=%u cpu_us=%u\n",
               duration_us, cpu_us);
    }
}

K_THREAD_DEFINE(calib_tid, CALIB_STACK, calib_thread,
                NULL, NULL, NULL, CALIB_PRIO, 0, 0);

static void watchdog_test(void)
{
    atomic_set(&duty_pct, 0);
    atomic_set(&estop, 1);

    if (valve_led.port) {
        gpio_pin_set_dt(&valve_led, 0);
    }

    atomic_set(&watchdog_test_stop_feed, 1);

    printk("watchdog test: valve closed; reset expected in <= %u ms\n",
           WATCHDOG_TIMEOUT_MS);
}

static void console_handle(char *line)
{
        if (strcmp(line, "help") == 0) {
                printk("commands: help status joy set <mv> clear calib threads "
                       "timing reset jitter <0|2|5> jitter report "
                       "estop reset estop report watchdog test "
                       "sensor test sensor reset\n");

        } else if (strcmp(line, "status") == 0) {
                printk("p=%d mV sp=%d mV duty=%d%% flow_x100=%d estop=%d "
                       "batches=%u backlog_peak=%ld lat_peak_us=%ld "
                       "samp_jitter_peak_us=%ld ctrl_period_peak_us=%ld "
                       "ctx_gap_peak_us=%ld sensor_fault=%ld\n",
                       (int)atomic_get(&pressure_mv),
                       (int)atomic_get(&setpoint_mv),
                       (int)atomic_get(&duty_pct),
                       (int)(flow_lpm * 100.0f),
                       (int)atomic_get(&estop),
                       flow_batches,
                       (long)atomic_get(&backlog_peak),
                       (long)atomic_get(&lat_peak_us),
                       (long)atomic_get(&sample_jitter_peak_us),
                       (long)atomic_get(&control_period_peak_us),
                       (long)atomic_get(&ctx_gap_peak_us),
                       (long)atomic_get(&sensor_fault));

        } else if (strcmp(line, "joy") == 0) {
                printk("joystick raw: %d mV\n", joystick_mv);

        } else if (strncmp(line, "set ", 4) == 0) {
                int new_setpoint = CLAMP(atoi(line + 4), 0, 3300);

                atomic_set(&setpoint_mv, new_setpoint);
                printk("setpoint = %d mV\n", new_setpoint);

        } else if (strcmp(line, "sensor test") == 0) {
                atomic_set(&pressure_fault_injected, 1);
                printk("sensor fault injection enabled\n");

        } else if (strcmp(line, "sensor reset") == 0) {
                atomic_set(&pressure_fault_injected, 0);
                atomic_set(&sensor_fault, 0);
                printk("sensor fault reset; use clear to resume control\n");

        } else if (strcmp(line, "clear") == 0) {
                if (atomic_get(&sensor_fault) != 0) {
                        printk("cannot clear: sensor fault active\n");
                } else {
                        atomic_set(&estop, 0);
                        atomic_set(&integral_mv, 0);
                        atomic_set(&estop_detect_cycle, 0);
                        printk("e-stop cleared\n");
                }

        } else if (strcmp(line, "calib") == 0) {
                cmd_calib();

        } else if (strcmp(line, "jitter report") == 0) {
                print_jitter_report();

        } else if (strncmp(line, "jitter ", 7) == 0) {
                int max_ms = atoi(line + 7);

                if (max_ms != 0 && max_ms != 2 && max_ms != 5) {
                        printk("use: jitter 0, jitter 2, or jitter 5\n");
                } else {
                        atomic_set(&actuator_jitter_max_ms, max_ms);
                        reset_jitter_metrics();
                        printk("actuator jitter set to 0..%d ms; metrics reset\n",
                               max_ms);
                }

        } else if (strcmp(line, "estop report") == 0) {
                printk("estop_trials=%ld estop_to_valve_peak_us=%ld\n",
                       (long)atomic_get(&estop_trials),
                       (long)atomic_get(&estop_to_valve_peak_us));

        } else if (strcmp(line, "estop reset") == 0) {
                atomic_set(&estop_detect_cycle, 0);
                atomic_set(&estop_to_valve_peak_us, 0);
                atomic_set(&estop_trials, 0);
                printk("e-stop statistics reset\n");

        } else if (strcmp(line, "watchdog test") == 0) {
                watchdog_test();

        } else if (strcmp(line, "threads") == 0) {
                thread_analyzer_print(0);

        } else if (strcmp(line, "timing reset") == 0) {
                atomic_set(&backlog_peak, 0);
                atomic_set(&lat_peak_us, 0);
                atomic_set(&sample_jitter_peak_us, 0);
                atomic_set(&control_period_peak_us, 0);
                atomic_set(&ctx_gap_peak_us, 0);
                atomic_set(&control_release_cycle, 0);
                atomic_set(&estop_detect_cycle, 0);
                atomic_set(&estop_to_valve_peak_us, 0);
                atomic_set(&estop_trials, 0);
                reset_jitter_metrics();
                printk("timing statistics reset\n");

        } else if (line[0] != '\0') {
                printk("? (try: help)\n");
        }
}

static void task_console(void)
{
	static char buf[32];
	static size_t len;
	unsigned char c;

#if DT_HAS_CHOSEN(zephyr_console)
	while (uart_poll_in(console_uart, &c) == 0) {
		instr_set(&instr_cons, 1);
		if (c == '\r' || c == '\n') {
			buf[len] = '\0';
			printk("\n");
			console_handle(buf);
			len = 0;
		} else if (len < sizeof(buf) - 1) {
			buf[len++] = c;
			printk("%c", c);
		}
		instr_set(&instr_cons, 0);
	}
#endif
}

#define CONSOLE_PRIO  9
#define CONSOLE_STACK 2048

static void console_thread(void *p1, void *p2, void *p3)
{
	while (1) {
		task_console();
		k_msleep(5);
	}
}

K_THREAD_DEFINE(console_tid, CONSOLE_STACK, console_thread,
		NULL, NULL, NULL, CONSOLE_PRIO, 0, 0);

/* ---- Bring-up + the loop -------------------------------------------------- */

static void init_hw(void)
{
	const struct gpio_dt_spec *outs[] = { &instr_samp, &instr_ctrl,
					      &instr_cons, &instr_tele,
					      &instr_flow, &instr_disp,
					      &valve_led };

	for (size_t i = 0; i < ARRAY_SIZE(outs); i++) {
		if (outs[i]->port) {
			gpio_pin_configure_dt(outs[i], GPIO_OUTPUT_INACTIVE);
		}
	}
#if HAS_ADC
	adc_channel_setup_dt(&adc_joy);
	adc_channel_setup_dt(&adc_pressure);
#endif
	if (flow_pulse.port) {
		gpio_pin_configure_dt(&flow_pulse, GPIO_INPUT);
		gpio_pin_interrupt_configure_dt(&flow_pulse,
						GPIO_INT_EDGE_TO_ACTIVE);
		gpio_init_callback(&flow_cb, flow_isr, BIT(flow_pulse.pin));
		gpio_add_callback(flow_pulse.port, &flow_cb);
	}
}

static void watchdog_start(void)
{
    struct wdt_timeout_cfg timeout_cfg = {
        .window = {
            .min = 0U,
            .max = WATCHDOG_TIMEOUT_MS,
        },
        .flags = WDT_FLAG_RESET_SOC,
        .callback = NULL,
    };

    if (!device_is_ready(watchdog)) {
        printk("watchdog unavailable\n");
        return;
    }

    watchdog_channel_id = wdt_install_timeout(watchdog, &timeout_cfg);

    if (watchdog_channel_id < 0) {
        printk("watchdog timeout install failed: %d\n",
               watchdog_channel_id);
        return;
    }

    int rc = wdt_setup(watchdog, 0);

    if (rc < 0) {
        printk("watchdog setup failed: %d\n", rc);
        watchdog_channel_id = -1;
        return;
    }

    printk("watchdog armed: %u ms\n", WATCHDOG_TIMEOUT_MS);
}

#define SAMPLING_PRIO  2
#define SAMPLING_STACK 1536

static void sampling_thread(void *p1, void *p2, void *p3)
{
	uint32_t released;
	uint32_t last_start = 0;
	int control_div = 0;

	while (1) {
		k_msgq_get(&tick_q, &released, K_FOREVER);

		atomic_val_t lat =
			k_cyc_to_us_floor32(k_cycle_get_32() - released);

		update_peak(&lat_peak_us, lat);

		uint32_t now = k_cycle_get_32();

		if (last_start != 0U) {
			uint32_t period_us =
				k_cyc_to_us_floor32(now - last_start);
			uint32_t jitter_us = period_us > SAMPLE_PERIOD_US ?
				period_us - SAMPLE_PERIOD_US :
				SAMPLE_PERIOD_US - period_us;

			update_peak(&sample_jitter_peak_us,
				    (atomic_val_t)jitter_us);
		}

		last_start = now;
		task_sampling();

		if (++control_div >= CONTROL_EVERY) {
			control_div = 0;

			atomic_set(&control_release_cycle,
		  		(atomic_val_t)k_cycle_get_32());
			k_sem_give(&control_sem);
		}
	}
}

K_THREAD_DEFINE(sampling_tid, SAMPLING_STACK, sampling_thread,
		NULL, NULL, NULL, SAMPLING_PRIO, 0, 0);

#define CONTROL_PRIO  3
#define CONTROL_STACK 1024

static void control_thread(void *p1, void *p2, void *p3)
{
	uint32_t last_start = 0;

	while (1) {
		k_sem_take(&control_sem, K_FOREVER);

		uint32_t now = k_cycle_get_32();
		uint32_t released =
			(uint32_t)atomic_get(&control_release_cycle);

		if (released != 0U) {
			uint32_t ctx_gap_us =
				k_cyc_to_us_floor32(now - released);

			update_peak(&ctx_gap_peak_us,
				    (atomic_val_t)ctx_gap_us);
		}

		if (last_start != 0U) {
			uint32_t period_us =
				k_cyc_to_us_floor32(now - last_start);

			update_peak(&control_period_peak_us,
				    (atomic_val_t)period_us);
		}

		last_start = now;
		task_control();

            if (watchdog_channel_id >= 0 &&
                atomic_get(&watchdog_test_stop_feed) == 0) {
                (void)wdt_feed(watchdog, watchdog_channel_id);
            }
	}
}

K_THREAD_DEFINE(control_tid, CONTROL_STACK, control_thread,
		NULL, NULL, NULL, CONTROL_PRIO, 0, 0);

int main(void)
{
	const struct k_work_queue_config cfg = {
		.name = "flow_wq",
	};

	k_work_queue_start(&flow_wq, flow_wq_stack,
			   K_THREAD_STACK_SIZEOF(flow_wq_stack),
			   5, &cfg);
	k_work_init(&flow_work, flow_work_fn);

	init_hw();
	watchdog_start();
	printk("SoilSense Control — kernel build (%s)\n", CONFIG_BOARD);
	printk("type 'help'\n");

	k_timer_start(&tick_timer, K_USEC(SAMPLE_PERIOD_US),
		      K_USEC(SAMPLE_PERIOD_US));

	return 0;
}


/*
 * ds18b20.c
 *
 *  Created on: Dec 20, 2026
 *      Author: pavelsobchenko
 */
#include "ds18b20.h"

/* DS18B20 commands */
#define DS18B20_CMD_SKIP_ROM         0xCC
#define DS18B20_CMD_CONVERT_T        0x44
#define DS18B20_CMD_READ_SCRATCHPAD  0xBE

#define DS18B20_CONV_TIME_MS         750
#define DS18B20_LSB_PER_DEGREE       16.0f


#define OW_T_RESET_LOW_US        480
#define OW_T_PRESENCE_SAMPLE_US   56
#define OW_T_RESET_RECOVERY_US   430

#define OW_T_WRITE1_LOW_US         2
#define OW_T_WRITE1_REST_US       64
#define OW_T_WRITE0_LOW_US        60

#define OW_T_READ_LOW_US           2
#define OW_T_READ_SAMPLE_US        4
#define OW_T_READ_REST_US         60

#define OW_T_RECOVERY_US          20
#define OW_T_START_US             20

typedef enum { OW_BUSY, OW_OK, OW_NO_DEVICE } ow_result_t;
typedef enum {
	OW_IDLE,
	OW_RESET_LOW, OW_RESET_SAMPLE, OW_RESET_END,
	OW_WRITE_0_LOW, OW_WRITE_NEXT_BIT,
	OW_READ_NEXT_BIT,
} ow_state_t;
static volatile ow_state_t  ow_state  = OW_IDLE;
static volatile ow_result_t ow_result = OW_NO_DEVICE;
static volatile uint8_t ow_tx_byte;
static volatile uint8_t ow_bits_left;
static volatile uint8_t ow_rx_bits_read;
static volatile uint8_t ow_rx_byte;
static uint8_t ow_present;

static struct ds18b20_struct {
	GPIO_TypeDef *port;
	uint16_t pin;
	TIM_HandleTypeDef *htim;
} ds;

static void ow_delay_us(uint16_t us);
static void ow_wait_short_us(uint16_t us);
static void ow_reset_start(void);
static void ow_write_bit_start(int bit);
static void ow_write_byte_start(uint8_t byte);
static void ow_read_bit_start(void);
static void ow_read_byte_start(void);

static inline __attribute__((always_inline)) uint16_t micros16(void) {
	return (uint16_t)ds.htim->Instance->CNT;
}

static inline __attribute__((always_inline)) void line_low(void) {
	ds.port->BSRR = (uint32_t)ds.pin << 16;
}
static inline __attribute__((always_inline)) void line_release(void) {
	ds.port->BSRR = ds.pin;
}
static inline __attribute__((always_inline)) int line_read(void) {
	return (ds.port->IDR & ds.pin) != 0;
}

static void ow_delay_us(uint16_t us) {
	__HAL_TIM_SET_COMPARE(ds.htim, TIM_CHANNEL_1, (uint16_t)(micros16() + us));
	__HAL_TIM_CLEAR_FLAG(ds.htim, TIM_FLAG_CC1);
	__HAL_TIM_ENABLE_IT(ds.htim, TIM_IT_CC1);
}

static void ow_wait_short_us(uint16_t us) {
	uint16_t start = micros16();
	while ((uint16_t)(micros16() - start) < us) { }
}

static void ow_reset_start(void) {
	if (ow_state != OW_IDLE) return;
	ow_result = OW_BUSY;
	ow_state  = OW_RESET_LOW;
	line_low();
	ow_delay_us(OW_T_RESET_LOW_US);
}

static void ow_write_bit_start(int bit) {
	line_low();

	if (bit) {
		ow_wait_short_us(OW_T_WRITE1_LOW_US);
		line_release();
		ow_state = OW_WRITE_NEXT_BIT;
		ow_delay_us(OW_T_WRITE1_REST_US);
	} else {
		ow_state = OW_WRITE_0_LOW;
		ow_delay_us(OW_T_WRITE0_LOW_US);
	}
}

static void ow_write_byte_start(uint8_t byte) {
	if (ow_state != OW_IDLE) return;
	ow_tx_byte = byte;
	ow_bits_left = 8;
	ow_result = OW_BUSY;
	ow_state = OW_WRITE_NEXT_BIT;
	ow_delay_us(OW_T_START_US);
}

static void ow_read_bit_start(void) {
	line_low();
	ow_wait_short_us(OW_T_READ_LOW_US);
	line_release();
	ow_wait_short_us(OW_T_READ_SAMPLE_US);
	if (line_read()) ow_rx_byte |= (1 << ow_rx_bits_read);
	ow_rx_bits_read++;
	ow_state = OW_READ_NEXT_BIT;
	ow_delay_us(OW_T_READ_REST_US);
}

static void ow_read_byte_start(void) {
	if (ow_state != OW_IDLE) return;
	ow_rx_byte = 0;
	ow_rx_bits_read = 0;
	ow_result = OW_BUSY;
	ow_state = OW_READ_NEXT_BIT;
	ow_delay_us(OW_T_START_US);
}

void ds18b20_init(GPIO_TypeDef *port, uint16_t pin, TIM_HandleTypeDef *htim) {
	ds.port = port;
	ds.pin = pin;
	ds.htim = htim;
}

ds18b20_status_t ds18b20_read_temp(float *temp) {
	static uint8_t step = 0;
	static uint32_t t0;
	static uint8_t lsb;

	if (ow_result == OW_BUSY) return DS18B20_BUSY;
	if (step > 0 && ow_result == OW_NO_DEVICE) {
		step = 0;
		return DS18B20_ERROR;
	}

	switch(step) {
	case 0: ow_reset_start(); break;
	case 1: ow_write_byte_start(DS18B20_CMD_SKIP_ROM); break;
	case 2: ow_write_byte_start(DS18B20_CMD_CONVERT_T); break;
	case 3: t0 = HAL_GetTick(); break;
	case 4:
		if (HAL_GetTick() - t0 < DS18B20_CONV_TIME_MS) return DS18B20_BUSY;
		ow_reset_start();
		break;
	case 5: ow_write_byte_start(DS18B20_CMD_SKIP_ROM); break;
	case 6: ow_write_byte_start(DS18B20_CMD_READ_SCRATCHPAD); break;
	case 7: ow_read_byte_start(); break;
	case 8: lsb = ow_rx_byte; ow_read_byte_start(); break;
	case 9:
		*temp = (int16_t)((ow_rx_byte << 8) | lsb) / DS18B20_LSB_PER_DEGREE;
		step = 0;
		return DS18B20_OK;
	}

	step++;
	return DS18B20_BUSY;
}

void handle_tim_callback() {
	__HAL_TIM_DISABLE_IT(ds.htim, TIM_IT_CC1);

	switch (ow_state) {
	case OW_RESET_LOW:
		line_release();
		ow_state = OW_RESET_SAMPLE;
		ow_delay_us(OW_T_PRESENCE_SAMPLE_US);
		break;
	case OW_RESET_SAMPLE:
		ow_present = (line_read() == 0);
		ow_state = OW_RESET_END;
		ow_delay_us(OW_T_RESET_RECOVERY_US);
		break;
	case OW_RESET_END:
		ow_result = ow_present ? OW_OK : OW_NO_DEVICE;
		ow_state  = OW_IDLE;
		break;
	case OW_WRITE_NEXT_BIT:
		if (ow_bits_left == 0) {
			ow_result = OW_OK;
			ow_state = OW_IDLE;
		} else {
			int bit = ow_tx_byte & 1;
			ow_tx_byte >>= 1;
			ow_bits_left--;
			ow_write_bit_start(bit);
		}
		break;
	case OW_WRITE_0_LOW:
		line_release();
		ow_state = OW_WRITE_NEXT_BIT;
		ow_delay_us(OW_T_RECOVERY_US);
		break;
	case OW_READ_NEXT_BIT:
		if (ow_rx_bits_read >= 8) {
			ow_result = OW_OK;
			ow_state = OW_IDLE;
		} else {
			ow_read_bit_start();
		}
		break;
	default:
		break;
	}
}

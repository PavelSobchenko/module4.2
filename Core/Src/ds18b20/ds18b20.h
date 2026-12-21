/*
 * ds18b20.h
 *
 *  Created on: 20 груд. 2026 р.
 *      Author: pavelsobchenko
 */

#ifndef SRC_DS18B20_DS18B20_H_
#define SRC_DS18B20_DS18B20_H_

#include "stm32f4xx_hal.h"

typedef enum { DS18B20_BUSY, DS18B20_OK, DS18B20_ERROR } ds18b20_status_t;

void ds18b20_init(GPIO_TypeDef *port, uint16_t pin, TIM_HandleTypeDef *htim);
ds18b20_status_t ds18b20_read_temp(float *temp);
void handle_tim_callback();

#endif /* SRC_DS18B20_DS18B20_H_ */

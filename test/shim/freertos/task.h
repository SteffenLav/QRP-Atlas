/* Host shim: single-threaded, a delay is nothing. */
#ifndef SHIM_TASK_H
#define SHIM_TASK_H
#include "freertos/FreeRTOS.h"
#define vTaskDelay(t) ((void)(t))
#endif

// Wired Switch Pro Controller protocol over the HID interface. See procon.c.
#ifndef PROCON_H
#define PROCON_H

#include <stdbool.h>
#include <stdint.h>

// Pro Controller buttons, as the three button bytes of an input report (bits 0-7, 8-15, 16-23)
enum {
    PC_Y = 1u << 0, PC_X = 1u << 1, PC_B = 1u << 2, PC_A = 1u << 3, PC_R = 1u << 6, PC_ZR = 1u << 7,
    PC_MINUS = 1u << 8, PC_PLUS = 1u << 9, PC_RSTICK = 1u << 10, PC_LSTICK = 1u << 11, PC_HOME = 1u << 12,
    PC_CAPTURE = 1u << 13,
    PC_DOWN = 1u << 16, PC_UP = 1u << 17, PC_RIGHT = 1u << 18, PC_LEFT = 1u << 19, PC_L = 1u << 22,
    PC_ZL = 1u << 23,
};

#define PC_STICK_CENTER 0x800
#define PC_STICK_RANGE  0x700                // full deflection either side (the factory calibration says so)

void procon_init(void);
void procon_set(uint32_t buttons, uint16_t lx, uint16_t ly);   // state for the next input reports
void procon_task(void);                      // main loop, after tud_task()
bool procon_streaming(void);                 // the host has started the input reports
void procon_status(void);

#endif

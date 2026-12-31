// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#define LAB_MAX 1082
#ifdef CM5_DEPLOY
#define LAB_REQUEST_MAX (26+40+1024+32)
void deploy_init(const uint8_t *pub, const uint8_t *key);
int lab_restarting(void);
void deploy_disconnect(void);
int deploy_valid(void);
int deploy_packet(const uint8_t *q, unsigned len);
#else
#define LAB_REQUEST_MAX 58
#endif
enum { LAB_KEY = 1, LAB_MOUSE, LAB_JOY };
typedef void (*lab_input)(unsigned kind, int x, int y, unsigned buttons);
void lab_init(const uint8_t key[32], uint64_t session, const char *label);
unsigned lab_packet(const uint8_t *req, unsigned len, uint8_t *reply, uint32_t ms);
void lab_frame(const uint32_t *pixels, unsigned width, unsigned height, uint32_t frames,
               lab_input input);
void lab_audio(const int16_t *samples, unsigned pairs, unsigned rate);
void lab_stats(uint32_t jit, uint32_t temp_mc, uint32_t throttle);
void lab_report(uint8_t value);
void lab_tach(uint32_t edges, uint32_t ms, uint32_t drive, uint32_t duty, uint32_t fault);
uint32_t lab_frames(void);
#ifdef CM5_MANAGED_LAB
enum { LAB_RESET = 1, LAB_REBOOT, LAB_TRY };
int lab_control(unsigned action);
void lab_contact(void);
#endif

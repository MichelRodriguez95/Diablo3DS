#pragma once

void ctr_lcd_backlight_on();
void ctr_lcd_backlight_off();

bool ctr_check_dsp();
bool ctr_is_n3ds();

void ctr_sys_init();

// Stop application workers while SDK services and their stacks are alive.
void ctr_sys_shutdown();

// Called after the SDK event pump returns, never from an APT hook.
void ctr_process_resume();
/** Whether the system wants the game to close. True at most ten times per second, until it does close. */
bool ctr_take_close_request();

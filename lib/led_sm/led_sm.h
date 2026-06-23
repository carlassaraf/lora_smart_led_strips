/**
 * @file led_sm.h
 * @brief NeoPixel LED state machine: load, display, blink, and rotate frames.
 *
 * Typical call sequence per frame:
 *   led_sm_start();               // clear buffer, enter LOADING
 *   led_sm_feed(chunk, n);        // called once per flash chunk
 *   led_sm_finish();              // triggers show on next led_sm_run() tick
 *   // then each loop iteration:
 *   led_sm_run();                 // drives blink/rotate timing
 *   if (led_sm_done()) led_sm_reset();
 *
 * Blink and rotation are mutually exclusive; whichever is set last wins.
 * Blink requires the caller to re-feed the frame when led_sm_blink_reload_needed().
 */

#ifndef LED_SM_H
#define LED_SM_H

#include <stdint.h>
#include <stdbool.h>

#define LED_COUNT    100
#define LED_BUF_SIZE (LED_COUNT * 3)   /* 300 bytes, BRG order */

typedef enum {
    LED_IDLE,
    LED_LOADING,        /* accumulating chunks from flash into pixel buffer   */
    LED_SENDING,        /* finish() called; next run() tick will show()       */
    LED_DONE,           /* frame shown with no blink/rotate active            */
    LED_BLINK_ON,       /* frame visible; waiting interval before blanking    */
    LED_BLINK_OFF,      /* strip blank; waiting interval before reload        */
    LED_BLINK_RELOAD,   /* caller must re-feed the frame from flash           */
    LED_ROTATING        /* shifting frame 1 LED right per interval, in-place  */
} led_sm_state_t;

/** @brief One-time hardware init; call once in setup() before any other led_sm call. */
void led_sm_init(void);

/** @brief Clear pixel buffer and enter LOADING; call before the first feed(). */
void led_sm_start(void);

/** @brief Append @p len bytes from @p data into the pixel buffer; ignored unless LOADING. */
void led_sm_feed(uint8_t *data, uint16_t len);

/** @brief Mark loading complete; the next led_sm_run() call will show the frame. */
void led_sm_finish(void);

/** @brief Advance blink/rotate timers and drive NeoPixel output; call every loop iteration. */
void led_sm_run(void);

/** @brief True when the current animation is complete (no blink/rotate active). */
bool led_sm_done(void);

/** @brief Stop all animation and return to IDLE. */
void led_sm_reset(void);

/** @brief Set blink interval in ms; 0 disables. Mutually exclusive with rotation. */
void led_sm_set_blink(uint16_t interval_ms);

/** @brief True when BLINK_OFF finished and the caller must re-feed the frame from flash. */
bool led_sm_blink_reload_needed(void);

/** @brief Set rotation interval in ms (1 LED right per tick); 0 disables. Mutually exclusive with blink. */
void led_sm_set_rot(uint16_t interval_ms);

/** @brief Zero blink and rotation intervals without changing state; call before request_file() to prevent inherited animation carrying over to the new frame. */
void led_sm_clear_animation(void);

#endif

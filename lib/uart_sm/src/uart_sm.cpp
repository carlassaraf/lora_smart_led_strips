#include "uart_sm.h"
#include <Arduino.h>
#include <string.h>

#define LINE_BUF_SIZE 16

static char    s_line_buf[LINE_BUF_SIZE];
static uint8_t s_buf_idx   = 0;
static char    s_msg[LINE_BUF_SIZE];
static bool    s_msg_ready = false;

void uart_sm_init(void) {
  s_buf_idx   = 0;
  s_msg_ready = false;
}

void uart_sm_run(void) {
  while (Serial.available() && !s_msg_ready) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (s_buf_idx > 0) {
        s_line_buf[s_buf_idx] = '\0';
        memcpy(s_msg, s_line_buf, s_buf_idx + 1);
        s_msg_ready = true;
        s_buf_idx   = 0;
      }
    } else if (s_buf_idx < LINE_BUF_SIZE - 1) {
      s_line_buf[s_buf_idx++] = c;
    }
  }
}

bool uart_sm_message_available(void) { return s_msg_ready; }

void uart_sm_get_message(char *payload) {
  strncpy(payload, s_msg, LINE_BUF_SIZE - 1);
  payload[LINE_BUF_SIZE - 1] = '\0';
  s_msg_ready = false;
}

bool uart_sm_rx_in_progress(void) { return false; }

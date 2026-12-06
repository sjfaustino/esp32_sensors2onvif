// HTTPS to Telegram for the hub's notifications (CamTelegramLink, cam_telegram.h).
#pragma once
#include <stdint.h>
#include "cam_telegram.h"

CamTelegramLink& hubTelegram();        // its task starts with the first request
CamTelegramLink& hubTelegramListen();  // a second, for listening for commands, so it never holds up the messages
uint32_t telegramStackLeast();         // the least free stack its task has had, in bytes; 0 before it has started

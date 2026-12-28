/*
 * flash.c
 *
 *  Created on: 29 May 2020
 *      Author: Ralim, MrTick
 */
#include "BSP.h"
#include "BSP_Flash.h"
#include "n32l40x_flash.h"
#include "string.h"
#define FLASH_PAGE_SIZE (0x200)

void flash_save_buffer(const uint8_t *buffer, const uint16_t length) {
  // TODO: implement length > FLASH_PAGE_SIZE and SETTINGS_START_PAGE not at page boundary
  uint8_t pageBackup[FLASH_PAGE_SIZE];
  memcpy(pageBackup, (uint8_t *)SETTINGS_START_PAGE, FLASH_PAGE_SIZE);

  // overwrite with given data:
  memcpy(pageBackup, buffer, length);

  FLASH_Unlock();
  resetWatchdog();

  FLASH_EraseOnePage(SETTINGS_START_PAGE);
  resetWatchdog();

  for (size_t offset = 0; offset < FLASH_PAGE_SIZE; offset += 4) {
    FLASH_ProgramWord(SETTINGS_START_PAGE + offset, *(uint32_t *)(pageBackup + offset));
    resetWatchdog();
  }

  FLASH_Lock();
  resetWatchdog();
}

void flash_read_buffer(uint8_t *buffer, const uint16_t length) { memcpy(buffer, (uint8_t *)SETTINGS_START_PAGE, length); }

#ifdef EMBER_UI
// Append-only log of 512 words: what the heater was doing when the power went away.
#define EMBER_LOG       ((volatile const uint32_t *)EMBER_LOG_PAGE)
#define EMBER_LOG_WORDS 512
#define EMBER_LOG_MAGIC 0xE5A50000u

static uint16_t logEnd(void) {
  uint16_t i = 0;
  while (i < EMBER_LOG_WORDS && EMBER_LOG[i] != 0xFFFFFFFF) {
    i++;
  }
  return i;
}

uint32_t emberLogLast(void) {
  const uint16_t end = logEnd();
  if (end == 0 || (EMBER_LOG[end - 1] & 0xFFFF0000u) != EMBER_LOG_MAGIC) {
    return 0;
  }
  return EMBER_LOG[end - 1] & 0xFFFF;
}

void emberLogWrite(uint8_t type, uint8_t value) {
  uint16_t end = logEnd();
  FLASH_Unlock();
  if (end >= EMBER_LOG_WORDS || (end > 0 && (EMBER_LOG[end - 1] & 0xFFFF0000u) != EMBER_LOG_MAGIC)) {
    resetWatchdog();
    FLASH_EraseOnePage(EMBER_LOG_PAGE);
    resetWatchdog();
    end = 0;
  }
  FLASH_ProgramWord(EMBER_LOG_PAGE + end * 4u, EMBER_LOG_MAGIC | ((uint32_t)type << 8) | value);
  FLASH_Lock();
}
#endif

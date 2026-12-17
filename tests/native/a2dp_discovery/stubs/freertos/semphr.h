#pragma once
#include <mutex>
using SemaphoreHandle_t = std::mutex *;
inline SemaphoreHandle_t xSemaphoreCreateMutex() { return new std::mutex; }
inline void vSemaphoreDelete(SemaphoreHandle_t mutex) { delete mutex; }
inline bool xSemaphoreTake(SemaphoreHandle_t mutex, unsigned) { mutex->lock(); return true; }
inline void xSemaphoreGive(SemaphoreHandle_t mutex) { mutex->unlock(); }

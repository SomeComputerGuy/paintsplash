#pragma once
#include <cstddef>
#include <cstdint>

namespace level {
constexpr size_t kMapName = 48, kFlagBytes = 0xBDC, kPeople = 96, kPerson = 44, kScoreBytes = 0x500;
constexpr size_t kPlacedAt = kMapName, kElsewhereAt = kPlacedAt + 1, kPositionAt = kPlacedAt + 4, kCountAt = kPositionAt + 12, kFlagsAt = kCountAt + 4;
constexpr size_t kPeopleAt = kFlagsAt + kFlagBytes, kScoresAt = kPeopleAt + kPeople * kPerson, kStateSize = kScoresAt + kScoreBytes;

const char* map_name();
uint32_t course_of(const char* map);
void on_swap();
uint32_t course();
bool state(uint8_t (&out)[kStateSize]);
}

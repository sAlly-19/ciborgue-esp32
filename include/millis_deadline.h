#pragma once

#include <stdint.h>

// Valid for deadlines scheduled less than half of the 32-bit clock cycle ahead.
constexpr bool millisDeadlineReached(uint32_t now, uint32_t deadline) {
    return uint32_t(now - deadline) < 0x80000000u;
}

static_assert(!millisDeadlineReached(0xfffffff0u, 0x10u), "deadline after rollover is pending");
static_assert(millisDeadlineReached(0x10u, 0x10u), "exact deadline is due");
static_assert(millisDeadlineReached(0x20u, 0xfffffff0u), "deadline before rollover is due");

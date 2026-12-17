#pragma once

#include "common/common_types.h"

void runAngardCorruptorStep();
void setAngardEnabled(bool enabled);
void setAngardRange(u32 start_address, u32 end_address);
void setAngardSpeed(u32 mutations_per_frame);
void setAngardMode(u32 mode);

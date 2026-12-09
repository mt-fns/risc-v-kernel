#pragma once
#include "defs.h"

struct spinlock {
    volatile int locked;
};


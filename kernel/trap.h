#pragma once
#include "defs.h"
#include "memlayout.h"
#include "vm.h"
#include "proc.h"

#ifdef SELFTEST
#include "selftest.h"
#endif

#define SSTATUS_SPIE (1 << 5)
#define SSTATUS_SPP (1 << 8)
#define SSTATUS_SIE (1 << 1)
#pragma once
#include <stdint.h>
struct PanelHealth { int saysOff = -1, saysOn = -1; uint32_t errors = 0, setUps = 0; };
extern PanelHealth gPanel;

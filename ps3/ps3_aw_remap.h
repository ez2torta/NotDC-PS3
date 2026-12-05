#pragma once
#include "types.h"

// Atomiswave BUTTONS screen: quick remap of A B C D E START COIN for the two players.
// kofxi: KOF XI labels (LP LK HP HK BLOWBACK); otherwise the Atomiswave JAMMA panel names (BUTTON 1-5).
void aw_remap_open(bool kofxi);
// pressed: MB_* bits. true when the player leaves the screen (settings saved).
bool aw_remap_input(u32 pressed);
void aw_remap_draw();

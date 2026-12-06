#pragma once
#include "types.h"

// Installs a MAME Atomiswave zip (<set>.zip, see dc/aw/aw_games.h) on the console, once:
// read the zip, inflate, check, decrypt, write <data_root>aw/<set>/roms/<chip>.dec and, last,
// <data_root>discs/<set>.aw. The descriptor is written only after every chip passed, so its presence
// means a full install. The work is cut into steps, so the menu can draw a progress bar between them.
// Plain C stdio and zlib: it also builds on a PC (misc/ check, tools).

struct AwGameInfo;

// The game a zip stands for, by its file name (case ignored): "fotns.zip" -> fotns. NULL if none.
const AwGameInfo* aw_zip_game(const char* zip_path);
const AwGameInfo* aw_game_by_id(const char* id);
const char* aw_info_title(const AwGameInfo* g);
const char* aw_info_id(const AwGameInfo* g);

// The descriptor an install of g writes: <data_root>discs/<id>.aw.
void aw_install_descriptor_path(const AwGameInfo* g, const char* data_root, char* out, u32 out_size);

// data_root ends with '/'. false: err says why (no file, wrong set, ...).
bool aw_install_begin(const char* zip_path, const char* data_root);
// Works through about `budget` output bytes. 1: more to do, 0: done, -1: failed (aw_install_error()).
int aw_install_step(u32 budget);
void aw_install_cancel();

u32 aw_install_permille();
const char* aw_install_status();     // the chip being written
const char* aw_install_error();
const char* aw_install_descriptor(); // valid after step() returned 0

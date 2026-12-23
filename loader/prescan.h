#pragma once

#include <string>

// Disk-scan of patterns.h against the installed CS2 files.
// Writes C:\larphop\prescan.log and prescan_netvars.txt. The window does not show those lines.
// Returns 0 when client.dll was read. Non-zero when the game folder or client.dll is missing.
// Does not inject. summary may be null.
int chadware_prescan(std::string* summary);

// The window reads this. 0 idle, 1 checking the install, 2 reading files, 3 updates,
// 4 opening the game, 5 waiting for it, 6 connecting, 7 ready,
// 8 no install, 9 files unreadable, 10 could not connect.
int chadware_stage();

void chadware_copy_status(std::string& out);

// Asks the running scan/wait to return. The caller still has to join the thread.
void chadware_cancel_job();

// Disk scan, then LoadLibrary of larphop.dll (or the previous dll name) into the game.
// launch_game starts CS2 through Steam when the process is not already running.
// Returns 0 on success, 1 when the scan or the dll is missing, 2 when the process never maps, 3 when connect fails.
int chadware_scan_and_inject(bool launch_game);

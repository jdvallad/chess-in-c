#ifndef ENGINE_SYZYGY_H
#define ENGINE_SYZYGY_H

#include "core/primitives.h"

#include <stdbool.h>

#define SYZYGY_DEFAULT_DIR "data/syzygy"

typedef enum syzygy_wdl {
    SYZYGY_WDL_LOSS = 0,
    SYZYGY_WDL_BLESSED_LOSS = 1,
    SYZYGY_WDL_DRAW = 2,
    SYZYGY_WDL_CURSED_WIN = 3,
    SYZYGY_WDL_WIN = 4
} syzygy_wdl;

// Inspect a directory for Syzygy 3/4/5-piece .rtbw/.rtbz tablebase files.
// Returns max piece count found (0 if none, 3..7).
int syzygy_scan_dir(const char *dir_path);

// Quick check whether tablebase files are installed in `data/syzygy`.
int syzygy_installed_pieces(void);

// Initialize / reload native Fathom Syzygy tables from `dir_path` (thread-safe).
// Returns true if >= 3-piece tables are loaded and ready for probing.
bool syzygy_init(const char *dir_path);

// Free loaded Fathom Syzygy tablebase mappings.
void syzygy_free(void);

// Maximum piece count supported by currently loaded Syzygy tables (0 if none).
int syzygy_max_pieces(void);

// Thread-safe WDL probe inside search / datagen (requires `half_move == 0`, no castling).
bool syzygy_probe_wdl(const chess *b, int half_move, syzygy_wdl *wdl_out);

// Mutex-guarded DTZ/WDL root probe returning the optimal legal move + score_cp + WDL.
bool syzygy_probe_root(const full_chess *game, bool use_rule50, u64 *best_move_out,
    int *score_cp_out, syzygy_wdl *wdl_out);

// Count total pieces on board (including both kings).
static inline int syzygy_piece_count(const chess *b) {
    return __builtin_popcountll(b->friendly_pieces | b->enemy_pieces);
}

#endif

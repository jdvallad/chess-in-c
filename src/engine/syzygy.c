#define _POSIX_C_SOURCE 200809L

#include "engine/syzygy.h"

#include "core/board.h"
#include "core/notation.h"
#include "engine/engine.h"
#include "third_party/fathom/tbprobe.h"

#include <dirent.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t g_syzygy_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic int g_syzygy_largest = 0;
static char g_syzygy_dir[256] = "";

static int count_pieces_in_tb_name(const char *fn) {
    // Syzygy filenames look like "KRvK.rtbw", "KRPvKR.rtbz", "KQvKP.rtbw"
    const char *dot = strrchr(fn, '.');
    if (!dot || (strcmp(dot, ".rtbw") != 0 && strcmp(dot, ".rtbz") != 0)) {
        return 0;
    }
    int pieces = 0;
    for (const char *p = fn; p < dot; p++) {
        if (*p == 'K' || *p == 'Q' || *p == 'R' || *p == 'B' || *p == 'N' || *p == 'P') {
            pieces++;
        }
    }
    return pieces;
}

int syzygy_scan_dir(const char *dir_path) {
    if (!dir_path || dir_path[0] == '\0') {
        return 0;
    }
    DIR *d = opendir(dir_path);
    if (!d) {
        return 0;
    }
    int max_p = 0;
    int files_found = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        int p = count_pieces_in_tb_name(de->d_name);
        if (p >= 3 && p <= 7) {
            files_found++;
            if (p > max_p) {
                max_p = p;
            }
        }
    }
    closedir(d);
    return (files_found > 0) ? max_p : 0;
}

int syzygy_installed_pieces(void) {
    return syzygy_scan_dir(SYZYGY_DEFAULT_DIR);
}

bool syzygy_init(const char *dir_path) {
    const char *use_dir = (dir_path && dir_path[0] != '\0') ? dir_path : SYZYGY_DEFAULT_DIR;
    pthread_mutex_lock(&g_syzygy_mu);
    if (strcmp(g_syzygy_dir, use_dir) != 0 || atomic_load(&g_syzygy_largest) == 0) {
        bool ok = tb_init(use_dir);
        if (ok && TB_LARGEST >= 3) {
            snprintf(g_syzygy_dir, sizeof(g_syzygy_dir), "%s", use_dir);
            atomic_store(&g_syzygy_largest, (int) TB_LARGEST);
        } else {
            atomic_store(&g_syzygy_largest, 0);
        }
    }
    int largest = atomic_load(&g_syzygy_largest);
    pthread_mutex_unlock(&g_syzygy_mu);
    return largest >= 3;
}

void syzygy_free(void) {
    pthread_mutex_lock(&g_syzygy_mu);
    tb_free();
    g_syzygy_dir[0] = '\0';
    atomic_store(&g_syzygy_largest, 0);
    pthread_mutex_unlock(&g_syzygy_mu);
}

int syzygy_max_pieces(void) {
    return atomic_load_explicit(&g_syzygy_largest, memory_order_relaxed);
}

typedef struct fathom_pos_args {
    uint64_t white;
    uint64_t black;
    uint64_t kings;
    uint64_t queens;
    uint64_t rooks;
    uint64_t bishops;
    uint64_t knights;
    uint64_t pawns;
    unsigned castling;
    unsigned ep;
    bool turn;
} fathom_pos_args;

static void extract_fathom_pos(const chess *b, fathom_pos_args *out) {
    bool flipped = is_flipped(b);
    chess canon = *b;
    if (flipped) {
        flip_perspective(&canon);
    }

    u64 f = canon.friendly_pieces;
    u64 e = canon.enemy_pieces;
    u64 occ = f | e;
    u64 pawns = canon.pawns & PAWN_MASK;
    u64 orth = canon.orthogonal_pieces;
    u64 diag = canon.diagonal_pieces;
    u64 kings = canon.kings;

    out->white = f;
    out->black = e;
    out->kings = kings;
    out->queens = orth & diag;
    out->rooks = orth & ~diag;
    out->bishops = diag & ~orth;
    out->knights = occ & ~(pawns | orth | diag | kings);
    out->pawns = pawns;
    out->turn = !flipped;

    unsigned c = 0u;
    if (canon.pawns & FRIENDLY & KINGSIDE) {
        c |= TB_CASTLING_K;
    }
    if (canon.pawns & FRIENDLY & QUEENSIDE) {
        c |= TB_CASTLING_Q;
    }
    if (canon.pawns & ENEMY & KINGSIDE) {
        c |= TB_CASTLING_k;
    }
    if (canon.pawns & ENEMY & QUEENSIDE) {
        c |= TB_CASTLING_q;
    }
    out->castling = c;

    unsigned ep = 0u;
    if (has_en_passant(b)) {
        int raw_ep = get_en_passant_offset(b); // always 40..47 in STM coords
        int canon_ep = flipped ? (raw_ep ^ 56) : raw_ep;
        ep = (unsigned) canon_ep;
    }
    out->ep = ep;
}

bool syzygy_probe_wdl(const chess *b, int half_move, syzygy_wdl *wdl_out) {
    if (!b || !wdl_out || half_move != 0) {
        return false;
    }
    int max_p = syzygy_max_pieces();
    int pc = syzygy_piece_count(b);
    if (max_p < 3 || pc < 3 || pc > max_p) {
        return false;
    }

    fathom_pos_args fp;
    extract_fathom_pos(b, &fp);
    if (fp.castling != 0u) {
        return false;
    }

    unsigned res = tb_probe_wdl(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
        fp.knights, fp.pawns, 0u, 0u, fp.ep, fp.turn);
    if (res == TB_RESULT_FAILED && fp.ep != 0u) {
        // Guard against pseudo-EP metadata when no legal EP capture exists
        res = tb_probe_wdl(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
            fp.knights, fp.pawns, 0u, 0u, 0u, fp.turn);
    }
    if (res == TB_RESULT_FAILED || res > TB_WIN) {
        return false;
    }
    *wdl_out = (syzygy_wdl) res;
    return true;
}

static bool match_tb_move_to_legal(
    const full_chess *game, unsigned tb_from, unsigned tb_to, unsigned tb_promo, u64 *move_out) {
    bool flipped = is_flipped(game->game);
    int s_from = flipped ? ((int) tb_from ^ 56) : (int) tb_from;
    int s_to = flipped ? ((int) tb_to ^ 56) : (int) tb_to;

    for (int i = 0; game->current_legal_moves[i] != NULL_MOVE; i++) {
        u64 lm = game->current_legal_moves[i];
        if (get_start_offset(lm) != s_from || get_end_offset(lm) != s_to) {
            continue;
        }
        u8 sp = get_start_piece(lm);
        u8 pr = get_promotion_piece(lm);
        if (tb_promo == TB_PROMOTES_NONE) {
            if (pr == sp) {
                *move_out = lm;
                return true;
            }
        } else {
            unsigned lm_pr = TB_PROMOTES_NONE;
            if (pr == FRIENDLY_QUEEN || pr == ENEMY_QUEEN) {
                lm_pr = TB_PROMOTES_QUEEN;
            } else if (pr == FRIENDLY_ROOK || pr == ENEMY_ROOK) {
                lm_pr = TB_PROMOTES_ROOK;
            } else if (pr == FRIENDLY_BISHOP || pr == ENEMY_BISHOP) {
                lm_pr = TB_PROMOTES_BISHOP;
            } else if (pr == FRIENDLY_KNIGHT || pr == ENEMY_KNIGHT) {
                lm_pr = TB_PROMOTES_KNIGHT;
            }
            if (lm_pr == tb_promo) {
                *move_out = lm;
                return true;
            }
        }
    }
    return false;
}

static int wdl_to_search_cp(unsigned wdl) {
    switch (wdl) {
    case TB_WIN: return 20000;
    case TB_LOSS: return -20000;
    default: return 0; // DRAW / CURSED_WIN / BLESSED_LOSS
    }
}

bool syzygy_probe_root(const full_chess *game, bool use_rule50, u64 *best_move_out,
    int *score_cp_out, syzygy_wdl *wdl_out) {
    if (!game || !game->game || game->is_game_over || !best_move_out) {
        return false;
    }
    int max_p = syzygy_max_pieces();
    int pc = syzygy_piece_count(game->game);
    if (max_p < 3 || pc < 3 || pc > max_p) {
        return false;
    }

    fathom_pos_args fp;
    extract_fathom_pos(game->game, &fp);
    if (fp.castling != 0u) {
        return false;
    }

    bool has_repeated = false;
    int check_back = (int) game->half_move_count;
    int start_idx = (int) game->move_count - check_back;
    if (start_idx < 0) {
        start_idx = 0;
    }
    for (int i = (int) game->move_count - 2; i >= start_idx; i -= 2) {
        if (chess_equal(&game->game_history[i], game->game)) {
            has_repeated = true;
            break;
        }
    }

    pthread_mutex_lock(&g_syzygy_mu);

    // Run tb_probe_root first (also validates position legality inside Fathom).
    unsigned root_res = tb_probe_root(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
        fp.knights, fp.pawns, (unsigned) game->half_move_count, 0u, fp.ep, fp.turn, NULL);
    if (root_res == TB_RESULT_FAILED && fp.ep != 0u) {
        root_res = tb_probe_root(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
            fp.knights, fp.pawns, (unsigned) game->half_move_count, 0u, 0u, fp.turn, NULL);
    }

    struct TbRootMoves rm;
    int dtz_ok = 0;
    if (root_res != TB_RESULT_FAILED && root_res != TB_RESULT_CHECKMATE
        && root_res != TB_RESULT_STALEMATE && has_repeated) {
        dtz_ok = tb_probe_root_dtz(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
            fp.knights, fp.pawns, (unsigned) game->half_move_count, 0u, fp.ep, fp.turn,
            has_repeated, use_rule50, &rm);
        if (!dtz_ok && fp.ep != 0u) {
            dtz_ok = tb_probe_root_dtz(fp.white, fp.black, fp.kings, fp.queens, fp.rooks, fp.bishops,
                fp.knights, fp.pawns, (unsigned) game->half_move_count, 0u, 0u, fp.turn,
                has_repeated, use_rule50, &rm);
        }
        if (!dtz_ok) {
            dtz_ok = tb_probe_root_wdl(fp.white, fp.black, fp.kings, fp.queens, fp.rooks,
                fp.bishops, fp.knights, fp.pawns, (unsigned) game->half_move_count, 0u, fp.ep,
                fp.turn, use_rule50, &rm);
        }
    }

    pthread_mutex_unlock(&g_syzygy_mu);

    // Prefer tb_probe_root shortest-DTZ move when available and rank-safe, else pick highest tbRank from rm.
    if (root_res != TB_RESULT_FAILED && root_res != TB_RESULT_CHECKMATE
        && root_res != TB_RESULT_STALEMATE) {
        unsigned r_wdl = TB_GET_WDL(root_res);
        u64 cand = NULL_MOVE;
        if (match_tb_move_to_legal(game, TB_GET_FROM(root_res), TB_GET_TO(root_res),
                TB_GET_PROMOTES(root_res), &cand)) {
            // If we have not repeated (or tb_probe_root respects DTZ directly), verify rank isn't penalized by repetition.
            bool rank_ok = true;
            if (dtz_ok && rm.size > 0 && has_repeated) {
                int best_rank = -100000;
                int cand_rank = -100000;
                bool flipped = is_flipped(game->game);
                int c_from = flipped ? (get_start_offset(cand) ^ 56) : get_start_offset(cand);
                int c_to = flipped ? (get_end_offset(cand) ^ 56) : get_end_offset(cand);
                for (unsigned i = 0; i < rm.size; i++) {
                    if (rm.moves[i].tbRank > best_rank) {
                        best_rank = rm.moves[i].tbRank;
                    }
                    if ((int) TB_MOVE_FROM(rm.moves[i].move) == c_from
                        && (int) TB_MOVE_TO(rm.moves[i].move) == c_to
                        && TB_MOVE_PROMOTES(rm.moves[i].move) == TB_GET_PROMOTES(root_res)) {
                        cand_rank = rm.moves[i].tbRank;
                    }
                }
                if (cand_rank < best_rank) {
                    rank_ok = false;
                }
            }
            if (rank_ok) {
                *best_move_out = cand;
                if (score_cp_out) {
                    *score_cp_out = wdl_to_search_cp(r_wdl);
                }
                if (wdl_out) {
                    *wdl_out = (syzygy_wdl) r_wdl;
                }
                return true;
            }
        }
    }

    if (dtz_ok && rm.size > 0) {
        unsigned best_idx = 0;
        for (unsigned i = 1; i < rm.size; i++) {
            if (rm.moves[i].tbRank > rm.moves[best_idx].tbRank) {
                best_idx = i;
            }
        }
        TbMove bm = rm.moves[best_idx].move;
        u64 cand = NULL_MOVE;
        if (match_tb_move_to_legal(
                game, TB_MOVE_FROM(bm), TB_MOVE_TO(bm), TB_MOVE_PROMOTES(bm), &cand)) {
            int rk = rm.moves[best_idx].tbRank;
            unsigned mapped_wdl = (rk >= 900) ? TB_WIN
                                : (rk > 0)    ? TB_CURSED_WIN
                                : (rk == 0)   ? TB_DRAW
                                : (rk > -900) ? TB_BLESSED_LOSS
                                              : TB_LOSS;
            *best_move_out = cand;
            if (score_cp_out) {
                *score_cp_out = wdl_to_search_cp(mapped_wdl);
            }
            if (wdl_out) {
                *wdl_out = (syzygy_wdl) mapped_wdl;
            }
            return true;
        }
    }

    return false;
}

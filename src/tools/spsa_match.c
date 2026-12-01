#define _POSIX_C_SOURCE 200809L

#include "core/attacks.h"
#include "core/board.h"
#include "core/game.h"
#include "core/movegen.h"
#include "core/notation.h"
#include "core/primitives.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SM_MATE_SCORE 100000
#define MAX_KV_OPTS   32
#define MAX_WORKERS   32

typedef struct kv_opt {
    char name[48];
    int val;
} kv_opt;

typedef struct opening_spec {
    bool is_fen;
    const char *spec;
} opening_spec;

static const opening_spec g_openings[] = {
    { true, "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1" },
    { true, "rnbqkbnr/pppppppp/8/8/3P4/8/PPP1PPPP/RNBQKBNR b KQkq - 0 1" },
    { true, "rnbqkbnr/pp1ppppp/8/2p5/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2" },
    { true, "r1bqkbnr/pppp1ppp/2n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R b KQkq - 3 3" },
    { true, "rnbqkbnr/ppp2ppp/4p3/3p4/3PP3/8/PPP2PPP/RNBQKBNR w KQkq - 0 3" },
    { true, "rnbqkbnr/pp2pppp/2p5/3p4/3PP3/8/PPP2PPP/RNBQKBNR w KQkq - 0 3" },
    { true, "rnbqkbnr/ppp1pppp/8/3p4/2PP4/8/PP2PPPP/RNBQKBNR b KQkq - 0 2" },
    { true, "r1bqkbnr/pppp1ppp/2n5/4p3/2B1P3/5N2/PPPP1PPP/RNBQK2R b KQkq - 3 3" },
    { true, "rnbqkb1r/pppppp1p/5np1/8/2PP4/2N5/PP2PPPP/R1BQKBNR b KQkq - 1 3" },
    { true, "rnbqkbnr/pppp1ppp/8/4p3/2P5/8/PP1PPPPP/RNBQKBNR w KQkq - 0 2" },
    { true, "rnbqkbnr/ppp1pppp/8/3p4/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2" },
    { true, "rnbqkb1r/pppp1ppp/5n2/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3" },
    { true, "rnbqkbnr/pp2pppp/3p4/2p5/3PP3/5N2/PPP2PPP/RNBQKB1R b KQkq - 0 3" },
    { true, "rnbqkbnr/ppp2ppp/3p4/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 0 3" },
    { true, "rnbqkbnr/ppp1pppp/8/3p4/3P1B2/8/PPP1PPPP/RN1QKBNR b KQkq - 1 2" },
    { true, "rnbqkb1r/ppp2ppp/4pn2/3p4/2PP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 0 4" },
    { true, "rnbqkb1r/pp2pppp/2p2n2/3p4/2PP4/2N2N2/PP2PPPP/R1BQKB1R b KQkq - 3 4" },
    { true, "rnbqkbnr/ppp1pppp/8/8/2pP4/5N2/PP2PPPP/RNBQKB1R b KQkq - 1 3" },
    { true, "rnbqk2r/pppp1ppp/4pn2/8/1bPP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 2 4" },
    { true, "rnbqkb1r/p1pp1ppp/1p2pn2/8/2PP4/5N2/PP2PPPP/RNBQKB1R w KQkq - 0 4" },
    { true, "rnbqkb1r/pppppppp/5n2/8/2P5/5N2/PP1PPPPP/RNBQKB1R b KQkq - 2 2" },
    { true, "rnbqkbnr/pp1ppppp/8/2p5/2P5/8/PP1PPPPP/RNBQKBNR w KQkq - 0 2" },
    { true, "rnbqkbnr/pppp1ppp/8/4p3/4PP2/8/PPPP2PP/RNBQKBNR b KQkq - 0 2" },
    { true, "r1bqkbnr/pppp1ppp/2n5/4p3/3PP3/5N2/PPP2PPP/RNBQKB1R b KQkq - 0 3" },
    { true, "rnbqkb1r/pp2pppp/3p1n2/2p5/4P3/2N2N2/PPPP1PPP/R1BQKB1R w KQkq - 2 4" },
    { true, "rnbqkb1r/pppppp1p/5np1/8/3P4/5N2/PPP1PPPP/RNBQKB1R w KQkq - 1 3" },
    { true, "rnbqkbnr/pp1p1ppp/4p3/2p5/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 0 3" },
    { true, "rnbqkbnr/ppp2ppp/4p3/3p4/3P4/5N2/PPP1PPPP/RNBQKB1R w KQkq - 0 3" },
    { true, "rnbqkbnr/pppp1ppp/4p3/8/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 0 2" },
    { true, "rnbqkb1r/ppp1pppp/5n2/3p4/3P4/5NP1/PPP1PP1P/RNBQKB1R b KQkq - 0 3" },
    { false, "e2e4 e7e5 g1f3 b8c6 f1b5 a7a6" },
    { false, "d2d4 d7d5 c2c4 e7e6 b1c3 g8f6" },
    { false, "e2e4 c7c5 g1f3 d7d6 d2d4 c5d4 f3d4 g8f6" },
    { false, "c2c4 e7e5 b1c3 g8f6 g1f3 b8c6" },
    { false, "d2d4 g8f6 c2c4 g7g6 b1c3 f8g7 e2e4 d7d6" },
    { false, "e2e4 e7e6 d2d4 d7d5 b1c3 g8f6" },
    { false, "e2e4 c7c6 d2d4 d7d5 b1c3 d5e4" },
    { false, "g1f3 d7d5 d2d4 g8f6 c2c4 c7c6" },
    { false, "e2e4 c7c5 g1f3 b8c6 d2d4 c5d4 f3d4 e7e6" },
    { false, "e2e4 d7d6 d2d4 g8f6 b1c3 g7g6" },
    { false, "c2c4 c7c5 b1c3 b8c6 g2g3 g7g6 f1g2 f8g7" },
    { false, "e2e4 e7e5 g1f3 g8f6 f3e5 d7d6" },
    { false, "d2d4 d7d5 c2c4 d5c4 e2e3 e7e5" },
    { false, "e2e4 c7c5 b1c3 b8c6 g1f3 d7d6 d2d4 c5d4" },
    { false, "d2d4 g8f6 c2c4 e7e6 g2g3 d7d5 f1g2" },
    { false, "e2e4 e7e6 d2d4 d7d5 e4e5 c7c5" },
    { false, "e2e4 c7c6 d2d4 d7d5 e4e5 c8f5" },
    { false, "e2e4 e7e5 b1c3 g8f6 f2f4 d7d5" },
    { false, "d2d4 f7f5 g2g3 g8f6 f1g2 e7e6" },
    { false, "g1f3 c7c5 c2c4 b8c6 b1c3 g8f6" },
    { false, "e2e4 g8f6 e4e5 f6d5 d2d4 d7d6" },
    { false, "d2d4 g8f6 c2c4 c7c5 d4d5 e7e6" },
    { false, "d2d4 g8f6 c2c4 g7g6 b1c3 d7d5" },
    { false, "e2e4 e7e5 g1f3 b8c6 d2d4 e5d4 f3d4 f8c5" },
    { false, "e2e4 c7c5 c2c3 d7d5 e4d5 d8d5" },
    { false, "e2e4 c7c5 b1c3 b8c6 f1b5 g7g6" },
    { false, "d2d4 d7d5 g1f3 g8f6 c2c4 e7e6 b1c3 f8e7" },
    { false, "c2c4 e7e5 b1c3 f8b4 c3d5 b4e7" },
    { false, "e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 d2d3" },
    { false, "g1f3 g8f6 c2c4 g7g6 b1c3 f8g7 d2d4 e8g8" },
};

static const int g_num_openings = (int) (sizeof(g_openings) / sizeof(g_openings[0]));

typedef struct uci_proc {
    pid_t pid;
    FILE *to_child;
    FILE *from_child;
} uci_proc;

typedef struct worker_ctx {
    int id;
    uci_proc p_a;
    uci_proc p_b;
    struct shared_ctx *shared;
} worker_ctx;

typedef struct batch_job {
    int pairs;
    bool use_nodes;
    int budget;
    unsigned int seed;
    kv_opt opts_a[MAX_KV_OPTS];
    int n_a;
    kv_opt opts_b[MAX_KV_OPTS];
    int n_b;
} batch_job;

typedef struct shared_ctx {
    char bin_path[256];
    char nnue_path[256];
    int hash_mb;
    int num_workers;

    pthread_mutex_t mu;
    pthread_cond_t cv_start;
    pthread_cond_t cv_done;
    int epoch;
    bool shutting_down;

    batch_job job;
    int next_pair;
    int active_workers;

    double score_a;
    int wins_a;
    int draws;
    int losses_a;
    int penta[5];
    u64 moves_a;
    u64 moves_b;
    u64 depth_a;
    u64 depth_b;
    u64 nodes_a;
    u64 nodes_b;
    double time_a;
    double time_b;
} shared_ctx;

static volatile sig_atomic_t g_stop = 0;
static pthread_mutex_t g_pid_mu = PTHREAD_MUTEX_INITIALIZER;
static pid_t g_child_pids[MAX_WORKERS * 2];
static int g_n_child_pids = 0;

static void register_child_pid(pid_t pid) {
    pthread_mutex_lock(&g_pid_mu);
    if (g_n_child_pids < MAX_WORKERS * 2) {
        g_child_pids[g_n_child_pids++] = pid;
    }
    pthread_mutex_unlock(&g_pid_mu);
}

static void kill_all_children(void) {
    pthread_mutex_lock(&g_pid_mu);
    for (int i = 0; i < g_n_child_pids; i++) {
        if (g_child_pids[i] > 0) {
            kill(g_child_pids[i], SIGTERM);
        }
    }
    pthread_mutex_unlock(&g_pid_mu);
}

static void handle_sig(int sig) {
    (void) sig;
    g_stop = 1;
}

static bool wait_token(uci_proc *p, const char *tok) {
    char line[4096];
    size_t len = strlen(tok);
    while (fgets(line, (int) sizeof(line), p->from_child)) {
        if (strncmp(line, tok, len) == 0) {
            return true;
        }
    }
    return false;
}

static bool spawn_uci(uci_proc *p, const char *bin, const char *nnue, int hash_mb) {
    int in_p[2], out_p[2];
    if (pipe(in_p) != 0 || pipe(out_p) != 0) {
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(in_p[0]);
        close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        return false;
    }
    if (pid == 0) {
        dup2(in_p[0], STDIN_FILENO);
        dup2(out_p[1], STDOUT_FILENO);
        close(in_p[0]);
        close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        execl(bin, bin, (char *) NULL);
        _exit(127);
    }
    close(in_p[0]);
    close(out_p[1]);
    register_child_pid(pid);
    p->pid = pid;
    p->to_child = fdopen(in_p[1], "w");
    p->from_child = fdopen(out_p[0], "r");
    if (!p->to_child || !p->from_child) {
        return false;
    }
    fprintf(p->to_child, "uci\n");
    fflush(p->to_child);
    if (!wait_token(p, "uciok")) {
        return false;
    }
    fprintf(p->to_child,
        "setoption name Hash value %d\n"
        "setoption name Threads value 1\n"
        "setoption name OwnBook value false\n"
        "setoption name UseSyzygy value false\n",
        hash_mb);
    if (nnue && nnue[0] != '\0') {
        fprintf(p->to_child, "setoption name EvalFile value %s\n", nnue);
    }
    fprintf(p->to_child, "isready\n");
    fflush(p->to_child);
    return wait_token(p, "readyok");
}

static void close_uci(uci_proc *p) {
    if (p->to_child) {
        fprintf(p->to_child, "quit\n");
        fflush(p->to_child);
        fclose(p->to_child);
        p->to_child = NULL;
    }
    if (p->from_child) {
        fclose(p->from_child);
        p->from_child = NULL;
    }
    if (p->pid > 0) {
        waitpid(p->pid, NULL, 0);
        p->pid = -1;
    }
}

static void apply_opts(uci_proc *p, const kv_opt *opts, int n_opts) {
    for (int i = 0; i < n_opts; i++) {
        fprintf(p->to_child, "setoption name %s value %d\n", opts[i].name, opts[i].val);
    }
    fprintf(p->to_child, "isready\n");
    fflush(p->to_child);
    wait_token(p, "readyok");
}

static void board_to_fen(const chess *b, u8 half_moves, u16 full_moves, char *fen) {
    chess wv = *b;
    bool btm = is_flipped(&wv);
    if (btm) {
        flip_perspective(&wv);
    }
    int idx = 0;
    for (int rank = 7; rank >= 0; rank--) {
        int empty = 0;
        for (int file = 0; file < 8; file++) {
            u8 pc = get_piece_at_offset(&wv, rank * 8 + file);
            if (pc == NONE) {
                empty++;
            } else {
                if (empty > 0) {
                    fen[idx++] = (char) ('0' + empty);
                    empty = 0;
                }
                fen[idx++] = piece_to_char(pc);
            }
        }
        if (empty > 0) {
            fen[idx++] = (char) ('0' + empty);
        }
        if (rank > 0) {
            fen[idx++] = '/';
        }
    }
    fen[idx++] = ' ';
    fen[idx++] = btm ? 'b' : 'w';
    fen[idx++] = ' ';
    int cs = idx;
    if (wv.pawns & FRIENDLY & KINGSIDE) {
        fen[idx++] = 'K';
    }
    if (wv.pawns & FRIENDLY & QUEENSIDE) {
        fen[idx++] = 'Q';
    }
    if (wv.pawns & ENEMY & KINGSIDE) {
        fen[idx++] = 'k';
    }
    if (wv.pawns & ENEMY & QUEENSIDE) {
        fen[idx++] = 'q';
    }
    if (idx == cs) {
        fen[idx++] = '-';
    }
    fen[idx++] = ' ';
    if (has_en_passant(b)) {
        int ep_file = get_en_passant_offset(b) - 40;
        fen[idx++] = (char) ('a' + ep_file);
        fen[idx++] = btm ? '3' : '6';
    } else {
        fen[idx++] = '-';
    }
    snprintf(fen + idx, MAX_FEN_LENGTH - (size_t) idx, " %u %u", (unsigned) half_moves,
        (unsigned) (full_moves > 0 ? full_moves : 1));
}

static void u64_to_uci(const chess *board, u64 m, char out[8]) {
    bool flip = is_flipped(board);
    int s = get_start_offset(m);
    int e = get_end_offset(m);
    if (flip) {
        s ^= 56;
        e ^= 56;
    }
    out[0] = (char) ('a' + (s & 7));
    out[1] = (char) ('1' + (s >> 3));
    out[2] = (char) ('a' + (e & 7));
    out[3] = (char) ('1' + (e >> 3));
    int pos = 4;
    u8 sp = get_start_piece(m);
    u8 pr = get_promotion_piece(m);
    if (pr != sp) {
        out[pos++] = (char) tolower((unsigned char) piece_to_char(pr));
    }
    out[pos] = '\0';
}

static bool search_one_move(uci_proc *p, const full_chess *game, bool use_nodes, int budget,
    u64 *out_mv, int *out_score_cp, int *out_depth, u64 *out_nodes, double *out_elapsed) {
    char start_fen[MAX_FEN_LENGTH];
    board_to_fen(&game->game_history[0], game->half_move_history[0], game->start_full_move,
        start_fen);

    size_t cap = 256 + (size_t) game->move_count * 7;
    char *cmd = (char *) malloc(cap);
    if (!cmd) {
        return false;
    }
    size_t pos = (size_t) snprintf(cmd, cap, "position fen %s", start_fen);
    if (game->move_count > 0) {
        pos += (size_t) snprintf(cmd + pos, cap - pos, " moves");
        for (int i = 0; i < game->move_count; i++) {
            char mv[8];
            u64_to_uci(&game->game_history[i], game->move_history[i], mv);
            pos += (size_t) snprintf(cmd + pos, cap - pos, " %s", mv);
        }
    }
    if (use_nodes) {
        snprintf(cmd + pos, cap - pos, "\ngo nodes %d\n", budget);
    } else {
        snprintf(cmd + pos, cap - pos, "\ngo movetime %d\n", budget);
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    fputs(cmd, p->to_child);
    fflush(p->to_child);
    free(cmd);

    char line[4096];
    char best_uci[16] = "";
    int depth = 0;
    int score_cp = 0;
    u64 nodes = 0;

    while (fgets(line, (int) sizeof(line), p->from_child)) {
        if (strncmp(line, "info ", 5) == 0) {
            const char *t;
            if ((t = strstr(line, " depth ")) != NULL) {
                depth = atoi(t + 7);
            }
            if ((t = strstr(line, " nodes ")) != NULL) {
                nodes = (u64) strtoull(t + 7, NULL, 10);
            }
            if ((t = strstr(line, " score cp ")) != NULL) {
                score_cp = atoi(t + 10);
            } else if ((t = strstr(line, " score mate ")) != NULL) {
                int m = atoi(t + 12);
                if (m > 0) {
                    score_cp = SM_MATE_SCORE - (2 * m - 1);
                } else if (m < 0) {
                    score_cp = -SM_MATE_SCORE - (2 * m);
                } else {
                    score_cp = -SM_MATE_SCORE;
                }
            }
        } else if (strncmp(line, "bestmove ", 9) == 0) {
            sscanf(line + 9, "%15s", best_uci);
            break;
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    *out_elapsed = (double) (t1.tv_sec - t0.tv_sec) + (double) (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    *out_depth = depth;
    *out_nodes = nodes;
    *out_score_cp = score_cp;
    *out_mv = static_encode_string(game, best_uci);
    return (*out_mv != NULL_MOVE);
}

static void setup_opening(full_chess *g, const opening_spec *op) {
    full_chess_initialize(g);
    g->is_static = true;
    if (op->is_fen) {
        set_from_fen(g, op->spec);
        g->is_static = true;
    } else {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s", op->spec);
        char *save = NULL;
        for (char *tok = strtok_r(buf, " ", &save); tok; tok = strtok_r(NULL, " ", &save)) {
            u64 m = static_encode_string(g, tok);
            if (m != NULL_MOVE) {
                make_move(g, m);
            }
        }
    }
}

static double play_one_game(uci_proc *p_a, uci_proc *p_b, const opening_spec *op, bool a_is_white,
    bool use_nodes, int budget, u64 *mv_a, u64 *dp_a, u64 *nd_a, double *tm_a, u64 *mv_b,
    u64 *dp_b, u64 *nd_b, double *tm_b) {
    full_chess *g = full_chess_create();
    setup_opening(g, op);

    fprintf(p_a->to_child, "ucinewgame\nisready\n");
    fflush(p_a->to_child);
    wait_token(p_a, "readyok");
    fprintf(p_b->to_child, "ucinewgame\nisready\n");
    fflush(p_b->to_child);
    wait_token(p_b, "readyok");

    int win_w_streak = 0, win_b_streak = 0, draw_streak = 0;
    int adjudicated = -1;
    int max_plies = 280;

    while (!g->is_game_over && (int) g->move_count < max_plies && !g_stop) {
        bool btm = is_flipped(g->game);
        bool a_turn = a_is_white ? !btm : btm;
        uci_proc *cur = a_turn ? p_a : p_b;

        u64 mv = NULL_MOVE;
        int sc = 0, dp = 0;
        u64 nd = 0;
        double el = 0.0;
        if (!search_one_move(cur, g, use_nodes, budget, &mv, &sc, &dp, &nd, &el)) {
            break;
        }
        if (a_turn) {
            (*mv_a)++;
            (*dp_a) += (u64) dp;
            (*nd_a) += nd;
            (*tm_a) += el;
        } else {
            (*mv_b)++;
            (*dp_b) += (u64) dp;
            (*nd_b) += nd;
            (*tm_b) += el;
        }

        make_move(g, mv);
        if (g->is_game_over) {
            break;
        }
        if (position_frequency(g) >= 3 || g->half_move_count >= 100) {
            adjudicated = 1;
            break;
        }

        int eval_w = btm ? -sc : sc;
        if (eval_w >= 750) {
            win_w_streak++;
            win_b_streak = 0;
            draw_streak = 0;
        } else if (eval_w <= -750) {
            win_b_streak++;
            win_w_streak = 0;
            draw_streak = 0;
        } else {
            win_w_streak = 0;
            win_b_streak = 0;
            if (g->move_count >= 70 && g->half_move_count >= 16 && abs(eval_w) <= 12) {
                draw_streak++;
            } else {
                draw_streak = 0;
            }
        }
        if (win_w_streak >= 6) {
            adjudicated = 2;
            break;
        }
        if (win_b_streak >= 6) {
            adjudicated = 0;
            break;
        }
        if (draw_streak >= 14) {
            adjudicated = 1;
            break;
        }
    }

    double w_res = 0.5;
    if (g->is_game_over) {
        if (!g->is_draw) {
            w_res = is_flipped(g->game) ? 1.0 : 0.0;
        }
    } else if (adjudicated == 2) {
        w_res = 1.0;
    } else if (adjudicated == 0) {
        w_res = 0.0;
    } else if (adjudicated == 1) {
        w_res = 0.5;
    }
    full_chess_delete(&g);
    return a_is_white ? w_res : (1.0 - w_res);
}

static void *worker_fn(void *arg) {
    worker_ctx *w = (worker_ctx *) arg;
    shared_ctx *s = w->shared;

    w->p_a.pid = -1;
    w->p_b.pid = -1;
    if (!spawn_uci(&w->p_a, s->bin_path, s->nnue_path, s->hash_mb)
        || !spawn_uci(&w->p_b, s->bin_path, s->nnue_path, s->hash_mb)) {
        fprintf(stderr, "[spsa_match] worker %d failed to spawn UCI engines\n", w->id);
        return NULL;
    }

    int seen_epoch = 0;
    while (true) {
        pthread_mutex_lock(&s->mu);
        while (!s->shutting_down && !g_stop && s->epoch == seen_epoch) {
            pthread_cond_wait(&s->cv_start, &s->mu);
        }
        if (s->shutting_down || g_stop) {
            pthread_mutex_unlock(&s->mu);
            break;
        }
        seen_epoch = s->epoch;
        batch_job job = s->job;
        pthread_mutex_unlock(&s->mu);

        apply_opts(&w->p_a, job.opts_a, job.n_a);
        apply_opts(&w->p_b, job.opts_b, job.n_b);

        double loc_score = 0.0;
        int loc_w = 0, loc_d = 0, loc_l = 0;
        int loc_penta[5] = { 0, 0, 0, 0, 0 };
        u64 mv_a = 0, dp_a = 0, nd_a = 0, mv_b = 0, dp_b = 0, nd_b = 0;
        double tm_a = 0.0, tm_b = 0.0;

        while (!g_stop) {
            pthread_mutex_lock(&s->mu);
            if (s->next_pair >= job.pairs) {
                pthread_mutex_unlock(&s->mu);
                break;
            }
            int pi = s->next_pair++;
            pthread_mutex_unlock(&s->mu);

            unsigned int idx = ((unsigned int) (job.seed * 2654435761u + (unsigned int) pi * 37u))
                               % (unsigned int) g_num_openings;
            const opening_spec *op = &g_openings[idx];

            double r1 = play_one_game(&w->p_a, &w->p_b, op, true, job.use_nodes, job.budget,
                &mv_a, &dp_a, &nd_a, &tm_a, &mv_b, &dp_b, &nd_b, &tm_b);
            double r2 = play_one_game(&w->p_a, &w->p_b, op, false, job.use_nodes, job.budget,
                &mv_a, &dp_a, &nd_a, &tm_a, &mv_b, &dp_b, &nd_b, &tm_b);

            loc_score += (r1 + r2);
            if (r1 > 0.75) {
                loc_w++;
            } else if (r1 < 0.25) {
                loc_l++;
            } else {
                loc_d++;
            }
            if (r2 > 0.75) {
                loc_w++;
            } else if (r2 < 0.25) {
                loc_l++;
            } else {
                loc_d++;
            }
            int pbin = (int) lround((r1 + r2) * 2.0);
            if (pbin < 0) {
                pbin = 0;
            }
            if (pbin > 4) {
                pbin = 4;
            }
            loc_penta[pbin]++;
        }

        pthread_mutex_lock(&s->mu);
        s->score_a += loc_score;
        s->wins_a += loc_w;
        s->draws += loc_d;
        s->losses_a += loc_l;
        for (int k = 0; k < 5; k++) {
            s->penta[k] += loc_penta[k];
        }
        s->moves_a += mv_a;
        s->depth_a += dp_a;
        s->nodes_a += nd_a;
        s->time_a += tm_a;
        s->moves_b += mv_b;
        s->depth_b += dp_b;
        s->nodes_b += nd_b;
        s->time_b += tm_b;
        s->active_workers--;
        if (s->active_workers == 0) {
            pthread_cond_signal(&s->cv_done);
        }
        pthread_mutex_unlock(&s->mu);
    }

    close_uci(&w->p_a);
    close_uci(&w->p_b);
    return NULL;
}

static int parse_kv_segment(const char *seg, kv_opt *out, int cap) {
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", seg);
    char *save = NULL;
    int n = 0;
    for (char *tok = strtok_r(buf, " \t\r\n", &save); tok && n < cap;
         tok = strtok_r(NULL, " \t\r\n", &save)) {
        char *eq = strchr(tok, '=');
        if (!eq || eq == tok) {
            continue;
        }
        *eq = '\0';
        snprintf(out[n].name, sizeof(out[n].name), "%s", tok);
        out[n].val = atoi(eq + 1);
        n++;
    }
    return n;
}

static bool parse_batch_line(const char *line, batch_job *job) {
    memset(job, 0, sizeof(*job));
    char copy[4096];
    snprintf(copy, sizeof(copy), "%s", line);

    char *p1 = strchr(copy, '|');
    if (!p1) {
        return false;
    }
    *p1 = '\0';
    char *seg_a = p1 + 1;
    char *p2 = strchr(seg_a, '|');
    if (!p2) {
        return false;
    }
    *p2 = '\0';
    char *seg_b = p2 + 1;

    char *save = NULL;
    char *cmd = strtok_r(copy, " \t\r\n", &save);
    if (!cmd || strcmp(cmd, "BATCH") != 0) {
        return false;
    }
    char *tok_pairs = strtok_r(NULL, " \t\r\n", &save);
    char *tok_mode = strtok_r(NULL, " \t\r\n", &save);
    char *tok_budget = strtok_r(NULL, " \t\r\n", &save);
    char *tok_seed = strtok_r(NULL, " \t\r\n", &save);
    if (!tok_pairs || !tok_mode || !tok_budget || !tok_seed) {
        return false;
    }

    job->pairs = atoi(tok_pairs);
    job->use_nodes = (strcmp(tok_mode, "nodes") == 0);
    job->budget = atoi(tok_budget);
    job->seed = (unsigned int) strtoul(tok_seed, NULL, 10);
    job->n_a = parse_kv_segment(seg_a, job->opts_a, MAX_KV_OPTS);
    job->n_b = parse_kv_segment(seg_b, job->opts_b, MAX_KV_OPTS);
    return (job->pairs > 0 && job->budget > 0);
}

int main(int argc, char **argv) {
    attacks_init();
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    shared_ctx s;
    memset(&s, 0, sizeof(s));
    snprintf(s.bin_path, sizeof(s.bin_path), "./build/chess_uci");
    s.nnue_path[0] = '\0';
    s.hash_mb = 32;
    s.num_workers = 6;
    pthread_mutex_init(&s.mu, NULL);
    pthread_cond_init(&s.cv_start, NULL);
    pthread_cond_init(&s.cv_done, NULL);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--bin") == 0 && i + 1 < argc) {
            snprintf(s.bin_path, sizeof(s.bin_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--nnue") == 0 && i + 1 < argc) {
            snprintf(s.nnue_path, sizeof(s.nnue_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) {
            s.num_workers = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--hash") == 0 && i + 1 < argc) {
            s.hash_mb = atoi(argv[++i]);
        }
    }
    if (s.num_workers < 1) {
        s.num_workers = 1;
    }
    if (s.num_workers > MAX_WORKERS) {
        s.num_workers = MAX_WORKERS;
    }

    worker_ctx workers[MAX_WORKERS];
    pthread_t th[MAX_WORKERS];
    for (int i = 0; i < s.num_workers; i++) {
        workers[i].id = i;
        workers[i].shared = &s;
        pthread_create(&th[i], NULL, worker_fn, &workers[i]);
    }

    printf("READY workers=%d openings=%d\n", s.num_workers, g_num_openings);
    fflush(stdout);

    char line[4096];
    while (!g_stop && fgets(line, (int) sizeof(line), stdin)) {
        if (strncmp(line, "QUIT", 4) == 0) {
            break;
        }
        batch_job job;
        if (!parse_batch_line(line, &job)) {
            printf("ERR bad_command\n");
            fflush(stdout);
            continue;
        }

        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);

        pthread_mutex_lock(&s.mu);
        s.job = job;
        s.next_pair = 0;
        s.active_workers = s.num_workers;
        s.score_a = 0.0;
        s.wins_a = 0;
        s.draws = 0;
        s.losses_a = 0;
        memset(s.penta, 0, sizeof(s.penta));
        s.moves_a = 0;
        s.moves_b = 0;
        s.depth_a = 0;
        s.depth_b = 0;
        s.nodes_a = 0;
        s.nodes_b = 0;
        s.time_a = 0.0;
        s.time_b = 0.0;
        s.epoch++;
        pthread_cond_broadcast(&s.cv_start);
        while (!g_stop && s.active_workers > 0) {
            pthread_cond_wait(&s.cv_done, &s.mu);
        }
        pthread_mutex_unlock(&s.mu);

        clock_gettime(CLOCK_MONOTONIC, &t1);
        double wall = (double) (t1.tv_sec - t0.tv_sec) + (double) (t1.tv_nsec - t0.tv_nsec) * 1e-9;
        if (g_stop) {
            break;
        }

        double da = (s.moves_a > 0) ? ((double) s.depth_a / (double) s.moves_a) : 0.0;
        double db = (s.moves_b > 0) ? ((double) s.depth_b / (double) s.moves_b) : 0.0;
        double na = (s.time_a > 1e-6) ? ((double) s.nodes_a / s.time_a) : 0.0;
        double nb = (s.time_b > 1e-6) ? ((double) s.nodes_b / s.time_b) : 0.0;

        printf("DONE score_a=%.1f games=%d w=%d d=%d l=%d penta=%d,%d,%d,%d,%d "
               "depth_a=%.2f depth_b=%.2f nps_a=%.0f nps_b=%.0f wall=%.2f\n",
            s.score_a, s.wins_a + s.draws + s.losses_a, s.wins_a, s.draws, s.losses_a,
            s.penta[0], s.penta[1], s.penta[2], s.penta[3], s.penta[4], da, db, na, nb, wall);
        fflush(stdout);
    }

    pthread_mutex_lock(&s.mu);
    s.shutting_down = true;
    pthread_cond_broadcast(&s.cv_start);
    pthread_mutex_unlock(&s.mu);

    if (g_stop) {
        kill_all_children();
    }
    for (int i = 0; i < s.num_workers; i++) {
        pthread_join(th[i], NULL);
    }
    return 0;
}

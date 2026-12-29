#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <iostream>
#include <cstdint>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>
#include <cmath>
#include <random>
#include "Int343_64.h"
#include "constants.h"
#include "utils.h"
#include "tests.h"

using namespace std;

//NOTE: GLOBAL = values that must be cleared or changed with a new turn or a new game.


/**********************************\
 ==================================
 
            Chess Board
 
 ==================================
\**********************************/

Int343 Bitboards[12]; //piece bitboards //GLOBAL
Int343 Occupancies[3]; //occupancy bitboards //GLOBAL
char SIDE = 0; //side to move //GLOBAL
int TURN = 0; //The current turn tracker //GLOBAL

#define MAX_DEPTH 20 //20
#define MAX_QDEPTH 24 //24
#define MAX_THREADS 8 //8
#define MAX_TURNS 1000 //Cap on number of turns

int DEPTH = MAX_DEPTH; //8
int QDEPTH = MAX_QDEPTH; //12
size_t THREAD_COUNT = MAX_THREADS;

enum { EASY, NORMAL, HARD };
int DIFFICULTY = NORMAL; //The app sets it per game; command line tools use HARD

struct Turn {
    U64 key;
    long move;
};

Turn TurnList[MAX_TURNS]; 

static inline void AddToTurnList(Turn turn) {
    if (TURN < MAX_TURNS) {
        TurnList[TURN] = turn;
        TURN++;
    }
}

void init_bitboards(char * fen) {
    // reset board position (bitboards)
    memset(Bitboards, 0ULL, sizeof(Bitboards));
    
    // reset occupancies (bitboards)
    memset(Occupancies, 0ULL, sizeof(Occupancies));
    
    // reset game state variables
    SIDE = 0;

    for (int depth = 0; depth < 7; depth++) {

        for (int rank = 0; rank < 7; rank++) {

            for (int file = 0; file < 7; file++) {
                int block = (depth * 49) + (rank * 7) + file;

                // match ascii pieces within FEN string
                if ((*fen >= 'a' && *fen <= 'z') || (*fen >= 'A' && *fen <= 'Z'))
                {
                    // init piece type
                    int piece = char_pieces[*fen];
                    
                    // set piece on corresponding bitboard
                    SetBit(Bitboards[piece], block);
                    
                    //printf("%d", piece);
                    // increment pointer to FEN string
                    
                }

                fen++;
            }
        }
    }

    fen++;

    SIDE = (*fen == 'w') ? white : black;

    //loop over white pieces to form occupancy boards
    for (int piece = T; piece <= S; piece++)
        Occupancies[white] |= Bitboards[piece];

    //loop over black pieces to form occupancy boards
    for (int piece = t; piece <= s; piece++)
        Occupancies[black] |= Bitboards[piece];

    Occupancies[both] |= Occupancies[white];
    Occupancies[both] |= Occupancies[black];
}

/**********************************\
 ==================================
 
           Move generator
 
 ==================================
\**********************************/

#define MAX_MOVE_COUNT_SIZE 400

struct Move {
    long encoding;
    int score;

    void Clear() {
        encoding = 0;
        score = 0;
    }
};

struct MoveStack {
    int count = 0;
    long move = 0;
    int static_eval = 0;
    Move moves[MAX_MOVE_COUNT_SIZE];

    void Add(Move move) {
        if (count >= MAX_MOVE_COUNT_SIZE) return;

        int i;
        for (i = count-1; (i >= 0 && moves[i].score < move.score); i--)
            moves[i+1] = moves[i];

        moves[i+1] = move;
        count++;
    }

    void Clear() {
        count = 0;
        move = 0;
        static_eval = 0;
    }
};

struct SearchResult {
    long final_move = 0;
    U64 final_hash_key = 0;
    int final_score = 0;
    char thread_id = 0;
    char flag = 0;
    int search_depth = 0;    // Deepest iteration started
    int completed_depth = 0; // Deepest iteration finished

    void Clear() {
        final_move = 0;
        final_hash_key = 0;
        final_score = 0;
        thread_id = 0;
        flag = NO_MOVE;
        search_depth = 0;
        completed_depth = 0;
    }
};

//Material + position score of one piece, white positive (icosas have no position score)
static inline int PieceScore(char side, char type, int block) {
    int position = (type == I) ? 0 : position_scores[type][(side == white) ? block : mirror_score[block]];
    return material_score[type + 6 * side] + ((side == white) ? position : -position);
}

 struct Global {
    Int343 bitboards[12];
    int material_position = 0; //Sum of PieceScore, kept up to date by MakeKnownMove and ReverseMove
    Int343 occupancies[3];
    long nodes_searched = 0;
    long killer_moves[2][MAX_DEPTH];
    int history_moves[12][343]; //history moves [piece][square]
    MoveStack mstack[MAX_DEPTH];
    MoveStack qstack[MAX_QDEPTH];
    SearchResult search_result;
    int pv_length[MAX_DEPTH]; // PV length [ply]
    long pv_table[MAX_DEPTH][MAX_DEPTH]; // PV table [ply][ply]
    int total_depth = 0;
    bool IsEndGame = false;
    char mopup = both; //Side far enough ahead to herd the other Sphere (both = none); set at the root
    SearchResult completed_result; // Last completed iteration
    Move root_moves[MAX_MOVE_COUNT_SIZE]; // Legal root moves, best first
    int root_count = -1; // -1 = not generated yet
    U64 path_keys[MAX_DEPTH + 1]; //Position keys along the search path (a leaf can sit at MAX_DEPTH)

    void CleanAndBuild(int id, bool EndGame) {
        for (int i = 0; i < 12; i++) bitboards[i] = Bitboards[i];
        for (int i = 0; i < 3; i++) occupancies[i] = Occupancies[i];
        material_position = 0;
        for (int i = 0; i < 12; i++) {
            Int343 pieces = bitboards[i]; int block;
            while ((block = ForwardScanPop(&pieces)) >= 0) material_position += PieceScore(i / 6, i % 6, block);
        }
        for (int depth = 0; depth < DEPTH; depth++) mstack[depth].Clear();
        for (int depth = 0; depth < QDEPTH; depth++) qstack[depth].Clear();
        nodes_searched = 0;
        memset(killer_moves, 0, sizeof(killer_moves));
        memset(history_moves, 0, sizeof(history_moves));
        memset(pv_table, 0, sizeof(pv_table));
        memset(pv_length, 0, sizeof(pv_length));
        total_depth = 0;
        IsEndGame = EndGame;
        mopup = both;
        root_count = -1;
        search_result.Clear();
        completed_result.Clear();
        search_result.thread_id = id;
    }
};

Global globals[MAX_THREADS]; //GLOBAL

// encode move
#define encode_move(source, target, piece, capture, promotion, side) \
    (source) |          \
    (target << 9) |     \
    (piece << 18) |     \
    (capture << 21) |   \
    (promotion << 24) |  \
    (side << 27)        \
    
// extract source block
//00000000000000000000000111111111
#define get_move_source(move) (move & 0x1FF)

// extract target block
//00000000000000111111111000000000
#define get_move_target(move) ((move & 0x3FE00) >> 9)

// extract piece bits
//00000000000111000000000000000000
#define get_move_piece(move) ((move & 0x1C0000) >> 18)

// extract capture bits
//00000000111000000000000000000000
#define get_move_capture(move) ((move & 0xE00000) >> 21)

// extract promotion flag
//00000111000000000000000000000000
#define get_move_promotion(move) ((move & 0x7000000) >> 24)

// extract side bit
//00001000000000000000000000000000
#define get_move_side(move) ((move & 0x8000000) >> 27)

#define GetTetraDoubleMoves(side, block) ((side == black && block < 97) ? (tetra_moves[side][block+49]) : ((side == white && block >= 245) ? (tetra_moves[side][block-49]) : (tetra_moves[side][block])))
#define GetValidTetraMoves(id, side, block) ((tetra_attacks[side][block] & globals[id].occupancies[!side]) | (tetra_moves[side][block] | GetTetraDoubleMoves(side, block)) ^ ((tetra_moves[side][block] | GetTetraDoubleMoves(side, block)) & globals[id].occupancies[both]))
#define GetValidDodecaMoves(id, side, block) (dodeca_attacks[block] ^ (dodeca_attacks[block] & globals[id].occupancies[side]))
#define GetValidSphereMoves(id, side, block) (sphere_attacks[block] ^ (sphere_attacks[block] & globals[id].occupancies[side]))
#define EncodeNullMove(side) (encode_move(0, 0, 0, 0, 0, side))

/*
* Process:
* 1.) attacks = octa/cube edges if they exist
* 2.) LOOP through octa/cube directions, ORing using the RAY classical method
* 3.) Return attacks
*/
inline Int343 GetOctaMoves(char id, int block) {
    Int343 attacks = octa_edge_masks[block];

    Int343 ray;
    char dir;
    for (int i = 0; i < 12 && (dir = octa_directions[block][i]) != NO_DIR; i++) {
        attacks |= RAYS[block][dir]; ray = RAYS[block][dir] & globals[id].occupancies[both];
        if (IsSet(ray)) attacks &= (dir % 2) ? ~RAYS[BitScanReverse(ray)][dir] : ~RAYS[BitScanForward(ray)][dir];
    }

    return attacks;
}

inline Int343 GetCubeMoves(char id, int block) {
    Int343 attacks = cube_edge_masks[block];

    Int343 ray;
    char dir;
    for (int i = 0; i < 6 && (dir = cube_directions[block][i]) != NO_DIR; i++) {
        attacks |= RAYS[block][dir]; ray = RAYS[block][dir] & globals[id].occupancies[both];
        if (IsSet(ray)) attacks &= (dir % 2) ? ~RAYS[BitScanReverse(ray)][dir] : ~RAYS[BitScanForward(ray)][dir];
    }

    return attacks;
}

//NOTE: Used for See XRay Calculations
inline Int343 GetOctaMoves(Int343 occ, int block) {
    Int343 attacks = octa_edge_masks[block];

    Int343 ray;
    char dir;
    for (int i = 0; i < 12 && (dir = octa_directions[block][i]) != NO_DIR; i++) {
        attacks |= RAYS[block][dir]; ray = RAYS[block][dir] & occ;
        if (IsSet(ray)) attacks &= (dir % 2) ? ~RAYS[BitScanReverse(ray)][dir] : ~RAYS[BitScanForward(ray)][dir];
    }

    return attacks;
}

//NOTE: Used for See XRay Calculations
inline Int343 GetCubeMoves(Int343 occ, int block) {
    Int343 attacks = cube_edge_masks[block];

    Int343 ray;
    char dir;
    for (int i = 0; i < 6 && (dir = cube_directions[block][i]) != NO_DIR; i++) {
        attacks |= RAYS[block][dir]; ray = RAYS[block][dir] & occ;
        if (IsSet(ray)) attacks &= (dir % 2) ? ~RAYS[BitScanReverse(ray)][dir] : ~RAYS[BitScanForward(ray)][dir];
    }

    return attacks;
}

#define GetTetraCaptures(id, side, block) (tetra_attacks[side][block] & globals[id].occupancies[!side])
#define GetDodecaCaptures(id, side, block) (dodeca_attacks[block] & globals[id].occupancies[!side])
#define GetSphereCaptures(id, side, block) (sphere_attacks[block] & globals[id].occupancies[!side])

inline Int343 GetPossibleTetraMoves(char side, int block) {
    return tetra_attacks[side][block] | tetra_moves[side][block] | GetTetraDoubleMoves(side, block);
}

inline Int343 GetPossibleDodecaMoves(int block) {
    return dodeca_attacks[block];
}

inline Int343 GetPossibleSphereMoves(int block) {
    return sphere_attacks[block];
}

inline Int343 GetPossibleOctaMoves(int block) {
    Int343 attacks;
    for (int dir = 6; dir < 18; dir++) attacks |= RAYS[block][dir];
    return attacks;
}

inline Int343 GetPossibleCubeMoves(int block) {
    Int343 attacks;
    for (int dir = 0; dir < 6; dir++) attacks |= RAYS[block][dir];
    return attacks;
}

#define IsPromotion(side, block) ((side == white && (block < 49)) || (side == black && (block >= 294)))
#define IsCapture(capture) (capture != NO_CAPTURE)

static inline int GetCapture(char id, char side, int target) {
    if (GetBit(globals[id].bitboards[tti(!side, T)], target))
        return T;
    else if (GetBit(globals[id].bitboards[tti(!side, D)], target))
        return D;
    else if (GetBit(globals[id].bitboards[tti(!side, O)], target))
        return O;
    else if (GetBit(globals[id].bitboards[tti(!side, C)], target))
        return C;
    else if (GetBit(globals[id].bitboards[tti(!side, I)], target))
        return I;
    else if (GetBit(globals[id].bitboards[tti(!side, S)], target))
        return S;

    return NO_CAPTURE;
}

//side = the attacking side
inline bool is_block_attacked(char id, int block, char side) {
    //Sliders: only build rays when an enemy slider is on one of the block's lines
    Int343 attackers = (side == white) ? (globals[id].bitboards[O] | globals[id].bitboards[I]) : (globals[id].bitboards[o] | globals[id].bitboards[i]);
    Int343 check = octa_lines[block] & attackers;
    if (IsSet(check)) {
        check = GetOctaMoves(id, block) & attackers;
        if (IsSet(check)) return true;
    }

    attackers = (side == white) ? (globals[id].bitboards[C] | globals[id].bitboards[I]) : (globals[id].bitboards[c] | globals[id].bitboards[i]);
    check = cube_lines[block] & attackers;
    if (IsSet(check)) {
        check = GetCubeMoves(id, block) & attackers;
        if (IsSet(check)) return true;
    }

    // attacked by dodecas
    check = dodeca_attacks[block] & ((side == white) ? globals[id].bitboards[D] : globals[id].bitboards[d]);
    if (IsSet(check)) return true;

    // attacked by tetras
    check = (side == white) ? (tetra_attacks[black][block] & globals[id].bitboards[T]) 
                                   : (tetra_attacks[white][block] & globals[id].bitboards[t]);
    if (IsSet(check)) return true;

    // attacked by Sphere
    check = sphere_attacks[block] & ((side == white) ? globals[id].bitboards[S] : globals[id].bitboards[s]);
    if (IsSet(check)) return true;

    return false;
}

#define IsInCheck(id, side, type, target, sphere_source)  ((type != S) ? is_block_attacked(id, sphere_source, !side) : is_block_attacked(id, target, !side))
//After a move from a position not in check, only a sphere move or a piece leaving a sphere line can expose the sphere
#define LeavesInCheck(id, side, type, source, target, sphere_source, in_check) \
    ((in_check || type == S || GetBit(octa_lines[sphere_source], source) || GetBit(cube_lines[sphere_source], source)) && IsInCheck(id, side, type, target, sphere_source))
#define GetSphereSource(id, side) ((side == white) ? BitScan(side, globals[id].bitboards[S]) : BitScan(side, globals[id].bitboards[s]))

// Moves the given move to the front, if present
static inline void MoveToFront(MoveStack &stack, long move) {
    if (move == 0) return;
    for (int i = 1; i < stack.count; i++) {
        if (stack.moves[i].encoding == move) {
            Move found = stack.moves[i];
            for (int j = i; j > 0; j--) stack.moves[j] = stack.moves[j - 1];
            stack.moves[0] = found;
            return;
        }
    }
}

static inline void HandlePVMove(char id, int ply, long move) {
    if (ply >= DEPTH - 1) return; //This check prevents a bus error 10
    // write PV move
    globals[id].pv_table[ply][ply] = move;
    
    // loop over the next ply
    for (int next_ply = ply + 1; next_ply < globals[id].pv_length[ply + 1]; ++next_ply)
        // copy move from deeper ply into a current ply's line
        globals[id].pv_table[ply][next_ply] = globals[id].pv_table[ply + 1][next_ply];
    
    // adjust PV length
    globals[id].pv_length[ply] = globals[id].pv_length[ply + 1];
}

/**********************************\
 ==================================
 
        Transposition Table
 
 ==================================
\**********************************/
enum {HASH_ALPHA, HASH_BETA, HASH_EXACT};

// 4-entry clusters, lockless (key ^ data) entries, generation aging
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define TT_SIZE_MB 64  // Mobile
#else
#define TT_SIZE_MB 256
#endif

#define TT_CLUSTER_SIZE 4
#define TT_CLUSTER_COUNT ((TT_SIZE_MB * 1024ULL * 1024ULL) / 64) // 64-byte clusters, power of two
#define TT_SCORE_OFFSET 131072 // Score stored in 18 bits
#define MATE_BOUND (MATE_VALUE - 1000)

struct TTEntry {
    atomic<U64> check; // key ^ data
    atomic<U64> data;  // move (28 bits) | score (18) | depth + 1 (8) | flag (2) | generation (8)
};

struct alignas(64) TTCluster {
    TTEntry entries[TT_CLUSTER_SIZE];
};

static TTCluster TransTable[TT_CLUSTER_COUNT];
extern atomic<bool> TIMEOUT_STOPPED;
extern atomic<bool> ABORT_GAME;
static uint8_t TT_GENERATION = 0;

struct TTData {
    bool hit;
    long move;
    int score;
    int depth;
    char flag;
};

#define TTDataMove(data) ((long)((data) & 0xFFFFFFFULL))
#define TTDataScore(data) ((int)(((data) >> 28) & 0x3FFFFULL) - TT_SCORE_OFFSET)
#define TTDataDepth8(data) ((int)(((data) >> 46) & 0xFFULL)) // depth + 1; 0 = empty
#define TTDataFlag(data) ((char)(((data) >> 54) & 0x3ULL))
#define TTDataGeneration(data) ((uint8_t)((data) >> 56))

static inline U64 PackTTData(long move, int score, int depth, char flag) {
    return ((U64)move & 0xFFFFFFFULL)
         | ((U64)(score + TT_SCORE_OFFSET) << 28)
         | ((U64)(depth + 1) << 46)
         | ((U64)flag << 54)
         | ((U64)TT_GENERATION << 56);
}

// Mate scores are stored relative to the node, not the root
static inline int value_to_tt(int score, int ply) {
    return (score >= MATE_BOUND) ? score + ply : (score <= -MATE_BOUND) ? score - ply : score;
}

static inline int value_from_tt(int score, int ply) {
    return (score >= MATE_BOUND) ? score - ply : (score <= -MATE_BOUND) ? score + ply : score;
}

U64 piece_keys[12][343]; //GLOBAL
U64 side_key; // Black to move

// init random hash keys
void init_random_keys()
{
    // update pseudo random number state
    random_state = 1804289383;

    // loop over piece codes
    for (int piece = T; piece <= s; piece++)
    {
        // loop over board squares
        for (int block = 0; block < 343; block++)
            // init random piece keys
            piece_keys[piece][block] = get_random_U64_number();
    }

    side_key = get_random_U64_number();
}

U64 BuildTranspositionKey(char side) {
    U64 key = 0;
    Int343 bitboard;
    int block;
    for (int piece = T; piece <= s; piece++) {
        bitboard = Bitboards[piece];
        while((block = ForwardScanPop(&bitboard)) >= 0) {
            key ^= piece_keys[piece][block];
        }
    }

    return (side == black) ? key ^ side_key : key;
}

static inline U64 MakeTTKey(U64 initial_key, long move) {
    if (move == NO_MOVE) return initial_key;

    char side = get_move_side(move);
    char type = get_move_piece(move);
    char capture = get_move_capture(move);
    char promotion = get_move_promotion(move);
    int source = get_move_source(move);
    int target = get_move_target(move);

    U64 key = initial_key ^ side_key;
    key ^= piece_keys[tti(side, type)][source];
    char arriving = promotion ? I : type;
    key ^= piece_keys[tti(side, arriving)][target];
    if (IsCapture(capture)) key ^= piece_keys[tti(!side, capture)][target];
    return key;
}

#define MakeNullMoveKey(key) ((key) ^ side_key)

void ClearTranspositionTable() {
    for (U64 c = 0; c < TT_CLUSTER_COUNT; c++) {
        for (int i = 0; i < TT_CLUSTER_SIZE; i++) {
            TransTable[c].entries[i].check.store(0, memory_order_relaxed);
            TransTable[c].entries[i].data.store(0, memory_order_relaxed);
        }
    }
    TT_GENERATION = 0;
}

void NewSearchTranspositionTable() {
    TT_GENERATION++;
}

// ply = plies from the root
static inline TTData ProbeTT(U64 key, int ply) {
    TTCluster &cluster = TransTable[key & (TT_CLUSTER_COUNT - 1)];
    for (int i = 0; i < TT_CLUSTER_SIZE; i++) {
        U64 data = cluster.entries[i].data.load(memory_order_relaxed);
        U64 check = cluster.entries[i].check.load(memory_order_relaxed);
        if (data != 0 && (check ^ data) == key) {
            return {true, TTDataMove(data), value_from_tt(TTDataScore(data), ply), TTDataDepth8(data) - 1, TTDataFlag(data)};
        }
    }
    return {false, 0, 0, -1, HASH_ALPHA};
}

static inline void WriteToHashTable(U64 hash_key, int ply_depth, int score, int alpha, int beta, long move, int ply) {
    if (TIMEOUT_STOPPED || ABORT_GAME) return; // Stopped searches are unreliable

    char flag;
    if (score >= beta) { score = beta; flag = HASH_BETA; }
    else if (score > alpha) { flag = HASH_EXACT; }
    else { score = alpha; flag = HASH_ALPHA; }

    if (ply_depth < 0) ply_depth = 0;
    if (ply_depth > 254) ply_depth = 254;

    TTCluster &cluster = TransTable[hash_key & (TT_CLUSTER_COUNT - 1)];
    TTEntry *replace = &cluster.entries[0];
    int replace_value = 1 << 30;

    for (int i = 0; i < TT_CLUSTER_SIZE; i++) {
        TTEntry &entry = cluster.entries[i];
        U64 data = entry.data.load(memory_order_relaxed);
        U64 check = entry.check.load(memory_order_relaxed);

        if (data != 0 && (check ^ data) == hash_key) { // Same position
            if (flag != HASH_EXACT && TTDataGeneration(data) == TT_GENERATION && ply_depth + 2 < TTDataDepth8(data) - 1) return;
            if (move == 0) move = TTDataMove(data);
            replace = &entry;
            break;
        }

        int age = (uint8_t)(TT_GENERATION - TTDataGeneration(data));
        int value = (data == 0) ? -(1 << 20) : TTDataDepth8(data) - 8 * age;
        if (value < replace_value) {
            replace_value = value;
            replace = &entry;
        }
    }

    U64 data = PackTTData(move, value_to_tt(score, ply), ply_depth, flag);
    replace->data.store(data, memory_order_relaxed);
    replace->check.store(hash_key ^ data, memory_order_relaxed);
}

// Use a stored score as the static eval when its bound allows
#define TTImprovesEval(tt, eval) ((tt).hit && ((tt).flag == HASH_EXACT || ((tt).flag == HASH_BETA && (tt).score > (eval)) || ((tt).flag == HASH_ALPHA && (tt).score < (eval))))

/**********************************\
 ==================================
 
             Evaluation
 
 ==================================
\**********************************/


//Change in material_position from a move
static inline int MoveScoreDelta(char side, int attacker, char capture, char promotion, int source, int target) {
    int delta = PieceScore(side, (promotion) ? I : attacker, target) - PieceScore(side, (promotion) ? T : attacker, source);
    if (IsCapture(capture)) delta -= PieceScore(!side, capture, target);
    return delta;
}

//Used by engine
//Alters the threaded bitboards
inline void MakeKnownMove(char id, char side, int attacker, char capture, char promotion, int source, int target) {
    globals[id].material_position += MoveScoreDelta(side, attacker, capture, promotion, source, target);
    if (!promotion) {
        PopBit(globals[id].bitboards[tti(side, attacker)], source);
        SetBit(globals[id].bitboards[tti(side, attacker)], target);
    }
    else {
        PopBit(globals[id].bitboards[tti(side, T)], source); //Remove tetra from side at source
        SetBit(globals[id].bitboards[tti(side, I)], target); //Add icosa to side at target
    }
    
    PopBit(globals[id].occupancies[side], source);
    SetBit(globals[id].occupancies[side], target);
    PopBit(globals[id].occupancies[both], source);
    SetBit(globals[id].occupancies[both], target);

    if (IsCapture(capture)) {
        PopBit(globals[id].bitboards[tti(!side, capture)], target);
        PopBit(globals[id].occupancies[!side], target);
    }
}

inline void ReverseMove(char id, char side, int attacker, char capture, char promotion, int source, int target) {
    globals[id].material_position -= MoveScoreDelta(side, attacker, capture, promotion, source, target);
    if (!promotion) {
        PopBit(globals[id].bitboards[tti(side, attacker)], target);
        SetBit(globals[id].bitboards[tti(side, attacker)], source);
    }
    else {
        PopBit(globals[id].bitboards[tti(side, I)], target); //Remove icosa from target
        SetBit(globals[id].bitboards[tti(side, T)], source); //Add tetra to source
    }
    
    PopBit(globals[id].occupancies[side], target);
    SetBit(globals[id].occupancies[side], source);
    PopBit(globals[id].occupancies[both], target);
    SetBit(globals[id].occupancies[both], source);
    if (IsCapture(capture)) {
        SetBit(globals[id].bitboards[tti(!side, capture)], target);
        SetBit(globals[id].occupancies[!side], target);
        SetBit(globals[id].occupancies[both], target);
    }
}

//Gets all attacks from a certain side
inline Int343 GetAttacksTo(char id, char attacking_side, int block) {
    Int343 attacks = (attacking_side == white) ? ((tetra_attacks[black][block] & globals[id].bitboards[T]) | 
                                                  (dodeca_attacks[block] & globals[id].bitboards[D]) |
                                                  (GetOctaMoves(id, block) & (globals[id].bitboards[O] | globals[id].bitboards[I])) |
                                                  (GetCubeMoves(id, block) & (globals[id].bitboards[C] | globals[id].bitboards[I])) |
                                                  (sphere_attacks[block] & globals[id].bitboards[S])) :
                                                 ((tetra_attacks[white][block] & globals[id].bitboards[t]) | 
                                                  (dodeca_attacks[block] & globals[id].bitboards[d]) |
                                                  (GetOctaMoves(id, block) & (globals[id].bitboards[o] | globals[id].bitboards[i])) |
                                                  (GetCubeMoves(id, block) & (globals[id].bitboards[c] | globals[id].bitboards[i])) |
                                                  (sphere_attacks[block] & globals[id].bitboards[s]));

    return attacks;
}

//Gets all attacks from both sides
inline Int343 GetAttacksTo(char id, int block) {
    Int343 attacks =    (tetra_attacks[black][block] & globals[id].bitboards[T]) | 
                        (tetra_attacks[white][block] & globals[id].bitboards[t]) | 
                        (dodeca_attacks[block] & (globals[id].bitboards[D] | globals[id].bitboards[d])) |
                        (GetOctaMoves(id, block) & (globals[id].bitboards[O] | globals[id].bitboards[I] | globals[id].bitboards[o] | globals[id].bitboards[i])) |
                        (GetCubeMoves(id, block) & (globals[id].bitboards[C] | globals[id].bitboards[I] | globals[id].bitboards[c] | globals[id].bitboards[c])) |
                        (sphere_attacks[block] & (globals[id].bitboards[S] | globals[id].bitboards[s]));                         
    return attacks;
}

inline bool HasSafeCheck(char id, char attacking_side, int sphere_block) {
    int block; Int343 attackers;
    
    //Attacked by Octas
    Int343 octa_moves = GetOctaMoves(id, sphere_block);
    octa_moves ^= (octa_moves & sphere_attacks[sphere_block]);
    attackers = octa_moves & ((attacking_side == white) ? globals[id].bitboards[O] : globals[id].bitboards[o]);
    while((block = ForwardScanPop(&attackers)) >= 0) {
        if (!is_block_attacked(id, block, !attacking_side)) return true;
    }

    //attacked by Cube
    Int343 cube_moves = GetCubeMoves(id, sphere_block);
    cube_moves ^= (cube_moves & sphere_attacks[sphere_block]);
    attackers = cube_moves & ((attacking_side == white) ? globals[id].bitboards[C] : globals[id].bitboards[c]);
    while((block = ForwardScanPop(&attackers)) >= 0) {
        if (!is_block_attacked(id, block, !attacking_side)) return true;
    }

    //attacked by Icosa  
    attackers = (cube_moves | octa_moves) & ((attacking_side == white) ? globals[id].bitboards[I] : globals[id].bitboards[i]);
    while((block = ForwardScanPop(&attackers)) >= 0) {
        if (!is_block_attacked(id, block, !attacking_side)) return true;
    }

    // attacked by dodecas
    attackers = dodeca_attacks[sphere_block] & ((attacking_side == white) ? globals[id].bitboards[D] : globals[id].bitboards[d]);
    while((block = ForwardScanPop(&attackers)) >= 0) {
        if (!is_block_attacked(id, block, !attacking_side)) return true;
    }

    return false;
}

//Calculates percentage of safe attacks in the region of the sphere at sphere_block.
//This region includes the sphere itself plus locations it can move to.
//The percentage returns as a positive integer greater than 1.
inline int GetSafeSphereRegionAttacksPercent(char id, char attacking_side, int sphere_block) {
    Int343 sphere_region = sphere_attacks[sphere_block];
    SetBit(sphere_region, sphere_block);

    Int343 attackers;
    int block, attack, safe_attacks = 0, sphere_attacks_count = Count(sphere_region);

    while ((block = ForwardScanPop(&sphere_region)) >= 0) {
        attackers = GetAttacksTo(id, attacking_side,  block);
        if ((attack = ForwardScanPop(&attackers)) >= 0) {
            if (!is_block_attacked(id, attack, !attacking_side)) safe_attacks++;
        } 
    }

    return (safe_attacks * 100) / sphere_attacks_count;
}

#define LAYER_MASK ((1ULL << 49) - 1)
#define COLUMN_NOT_FIRST 0x1FBF7EFDFBF7EULL //Columns with a lower neighbor in the same row
#define COLUMN_NOT_LAST 0xFDFBF7EFDFBFULL //Columns with a higher neighbor in the same row

//The 49 blocks of one depth layer
static inline U64 GetLayer(const Int343 &bitboard, int depth) {
    int start = depth * 49, word = start / 64, offset = start % 64;
    U64 layer = bitboard.Bits[5 - word] >> offset;
    if (offset > 15) layer |= bitboard.Bits[4 - word] << (64 - offset);
    return layer & LAYER_MASK;
}

//Tetras with no tetra in a neighboring column, on any layer
static inline int CountIsolatedTetras(const Int343 &tetras) {
    U64 layers[7], columns = 0;
    for (int d = 0; d < 7; d++) columns |= (layers[d] = GetLayer(tetras, d));
    U64 supported = ((columns << 1) & COLUMN_NOT_FIRST) | ((columns >> 1) & COLUMN_NOT_LAST) | (columns << 7) | (columns >> 7);
    int count = 0;
    for (int d = 0; d < 7; d++) count += __builtin_popcountll(layers[d] & ~supported);
    return count;
}

//Material of one side, Tetras included or not
static inline int SideMaterial(char id, char side, bool tetras) {
    int total = 0;
    for (int type = tetras ? T : D; type < S; type++) total += Count(globals[id].bitboards[tti(side, type)]) * material_score[type];
    return total;
}

#define MOPUP_LEAD 800 //Material lead that starts mop-up
#define MOPUP_DEFENCE 500 //Most non-Tetra material the defender may have
//Side to herd with, decided once per search: far ahead in the endgame against little defence
static inline char MopUpSide(char id) {
    for (char strong = white; strong <= black; strong++) {
        int defence = SideMaterial(id, !strong, false);
        int lead = SideMaterial(id, strong, true) - defence - Count(globals[id].bitboards[tti(!strong, T)]) * material_score[T];
        if (defence <= MOPUP_DEFENCE && lead >= MOPUP_LEAD) return strong;
    }
    return both;
}

//Mop-up: fewer escape squares, Sphere at the edge, winning Sphere close by
//This method exists to prevent aimless checking and mating near the end game, which
//can produce drawn out games.
static inline int MopUp(char id, char strong) {
    char weak = !strong;
    Int343 *bb = globals[id].bitboards;
    int weak_block = BitScan(weak, bb[tti(weak, S)]), strong_block = BitScan(strong, bb[tti(strong, S)]);
    PopBit(globals[id].occupancies[weak], weak_block); PopBit(globals[id].occupancies[both], weak_block); //Lines through the Sphere stay attacked
    Int343 region = sphere_attacks[weak_block] ^ (sphere_attacks[weak_block] & globals[id].occupancies[weak]);
    int block, escapes = 0;
    while ((block = ForwardScanPop(&region)) >= 0) escapes += !is_block_attacked(id, block, strong);
    SetBit(globals[id].occupancies[weak], weak_block); SetBit(globals[id].occupancies[both], weak_block);

    int wx = weak_block % 7, wy = (weak_block / 7) % 7, wz = weak_block / 49;
    int sx = strong_block % 7, sy = (strong_block / 7) % 7, sz = strong_block / 49;
    int edge = abs(wx - 3) + abs(wy - 3) + abs(wz - 3);
    int distance = MaxValue(MaxValue(abs(wx - sx), abs(wy - sy)), abs(wz - sz));
    bool stalemate_risk = !escapes && !is_block_attacked(id, weak_block, strong); //No escape reward for a stalemate
    return (stalemate_risk ? 0 : 30 * (18 - escapes)) + 10 * edge - 10 * distance;
}

inline int Evaluation(char id, char side, bool full_eval) {
    int block, score = globals[id].material_position; Int343 bitboard;

    if (globals[id].IsEndGame) score += (side == white) ? 3 : -3; //Add points for tempo
    else score += (side == white) ? 10 : -10; //Add points for tempo

    if (full_eval) {
        score += 10 * (CountIsolatedTetras(globals[id].bitboards[t]) - CountIsolatedTetras(globals[id].bitboards[T]));

        //Sphere safety, for the side to move
        bitboard = globals[id].bitboards[tti(side, S)]; 
        if ((block = ForwardScanPop(&bitboard)) >= 0) {
            int danger = (globals[id].IsEndGame) ? GetSafeSphereRegionAttacksPercent(id, !side, block) : HasSafeCheck(id, !side, block) * 7;
            score += (side == white) ? -danger : danger;
        }

        char mopup = globals[id].mopup;
        if (mopup != both) score += (mopup == white) ? MopUp(id, white) : -MopUp(id, black);
    }

    return score * ((side == white) ? 1 : -1);
}

//See Helper Function
static inline Int343 getLeastValuablePiece(char id, Int343 attadef, char side, char &piece)
{
    Int343 subset;
    for (piece = (6 * side); piece <= S + (6 * side); piece++) {
        subset = attadef & globals[id].bitboards[piece];
        if ( IsSet(subset) ) {
            piece = piece % 6;
            return GetFirstBit(subset); // single bit
        }
    }

    subset = {0, 0, 0, 0, 0, 0};
    return subset;
}

//See = Static Exchange Evaluation
//Needed for scoring captures. Returns a positive, negative or zero value.
//Positive value is good, zero value is draw, and negative is bad
//TODO: Improve how XRay Moves are handled in SEE. There are some inefficiencies
static inline int See(char id, char side, char piece, char capture, int source, int target) {
    int gain[32], d = 0;
    Int343 mayXray =    globals[id].bitboards[T] | globals[id].bitboards[t] | 
                        globals[id].bitboards[O] | globals[id].bitboards[o] |
                        globals[id].bitboards[C] | globals[id].bitboards[c] |
                        globals[id].bitboards[I] | globals[id].bitboards[i];

    Int343 fromSet; SetBit(fromSet, source);
    Int343 occ = globals[id].occupancies[both];
    Int343 attadef = GetAttacksTo(id, target);
    gain[d] = material_score[capture];

    do {
        d++; side = !side; // next depth and side
        
        gain[d]  = material_score[piece] - gain[d-1]; // speculative store, if defended
        if (MaxValue(-gain[d-1], gain[d]) < 0) break; // pruning does not influence the result
        attadef ^= fromSet; // reset bit in set to traverse
        occ     ^= fromSet; // reset bit in temporary occupancy (for x-Rays)

        if ( IsSet((fromSet & mayXray)) ) {
            mayXray ^= fromSet;
            attadef |= (GetOctaMoves(occ, target) | GetCubeMoves(occ, target)) & (mayXray ^ attadef);
        }

        fromSet  = getLeastValuablePiece (id, attadef, side, piece);

    } while (IsSet(fromSet));

    while (--d)
        gain[d-1] = -MaxValue(-gain[d-1], gain[d]);

    return gain[0];
}

static inline int ScoreMove(char id, int list_index, long move, char side, char type, char capture, char promotion, int target) {
    //If PV Move
    if (globals[id].pv_table[0][list_index] == move && move != 0) {
        return 20000;
    }
    else if (IsCapture(capture)) {
        int seeValue = See(id, side, type, capture, get_move_source(move), target);
        if (seeValue >= 0)
            return seeValue + ((promotion) ? 9000 : 8000);
        else
            return seeValue;
    }
    else if (promotion) { // Note: code possibly improve ordering through having a promotion + capture > promotion
        return 9000; //Made up number for promotion relative to the mvv_lva lookup table;
    }
    else {
        if (globals[id].killer_moves[0][list_index] == move) {
            return 8000;
        }
        else if (globals[id].killer_moves[1][list_index] == move) {
            return 7000;
        }
        else {
            //return globals[id].history_moves[tti(side, type)][target]; //This is possibly buggy
            if (globals[id].history_moves[tti(side, type)][target] > 0) {
                return 1000 + (globals[id].history_moves[tti(side, type)][target] / 100);
            }
            else
                return 0;
        } 
    }
    
    return 0;
}

#define ScoreCapture(type, capture) (IsCapture(capture) ? mvv_lva[type][capture] : 0);

/**********************************\
 ==================================
 
           Move Generation
 
 ==================================
\**********************************/
#define MAX_REPEATED 64
U64 RepeatedKeys[MAX_REPEATED]; //Positions seen twice at or before the root
int RepeatedCount = 0;

//Lists the game's positions (root included) that occurred twice; set once per search
static void FindRepeatedKeys(U64 root_key) {
    RepeatedCount = 0;
    bool root_listed = TURN > 0 && TurnList[TURN-1].key == root_key;
    for (int i = TURN - 1; i >= 0 && RepeatedCount < MAX_REPEATED; i--) {
        U64 key = TurnList[i].key;
        int count = (key == root_key && !root_listed);
        for (int j = 0; j < TURN; j++) count += TurnList[j].key == key;
        bool listed = false;
        for (int k = 0; k < RepeatedCount; k++) listed |= RepeatedKeys[k] == key;
        if (count >= 2 && !listed) RepeatedKeys[RepeatedCount++] = key;
    }
}

//Draw in the search: a position repeated after the root, or seen a third time in the game
static inline bool IsSearchRepetition(char id, int list_index, U64 key) {
    for (int i = list_index - 4; i > 0; i -= 2) if (globals[id].path_keys[i] == key) return true;
    for (int i = 0; i < RepeatedCount; i++) if (RepeatedKeys[i] == key) return true;
    return false;
}

#define EMPTY_MOVE_THRESHOLD 150 //Plies without a capture or tetra move before a draw (75 moves each)

static inline bool IsRepeated(U64 new_position) {
    if (TURN >= 8 && (new_position == TurnList[TURN-4].key || new_position == TurnList[TURN-6].key || new_position == TurnList[TURN-8].key)) {
        return true;
    }

    return false;
}

bool IsThreefoldRepetition(U64 move_key) {
    if (TURN >= MAX_TURNS) return true;

    //threefold repetition: two earlier occurrences plus this one
    int repetition_counter = 0;
    for (int i = (TURN < MAX_TURNS) ? TURN-2 : (MAX_TURNS / 4); i >= 0; i--) {
        if (move_key == TurnList[i].key) repetition_counter++;
        if (repetition_counter >= 2) {
            return true;
        }
    }

    return false;
}

//Draw after EMPTY_MOVE_THRESHOLD plies without a capture or tetra move
bool IsEmptyMoveRule(long move) {
    if (TURN >= MAX_TURNS) return true;

    bool fifty_rule = false;
    if (TURN >= EMPTY_MOVE_THRESHOLD && get_move_piece(move) != T && !IsCapture(get_move_capture(move))) {
        fifty_rule = true;
        int cap = 0;
        char type, capture;
        for (int i = (TURN < MAX_TURNS) ? TURN-1 : MAX_TURNS-1; cap < EMPTY_MOVE_THRESHOLD && i >= 0; i--, cap++) {
            type = get_move_piece(TurnList[i].move);
            capture = get_move_capture(TurnList[i].move);
            if (type == T || IsCapture(capture)) {
                fifty_rule = false;
                break;
            }
        }
    }

    return fifty_rule;
}

//Dead position: checkmate is impossible when only Spheres and Octas on odd squares remain
static inline bool IsDeadPosition(char id) {
    Int343 *bb = globals[id].bitboards;
    Int343 others = globals[id].occupancies[both] ^ bb[S] ^ bb[s] ^ bb[O] ^ bb[o];
    if (IsSet(others)) return false;
    Int343 octas = bb[O] | bb[o]; int block;
    while ((block = ForwardScanPop(&octas)) >= 0)
        if (block % 2 == 0) return false;
    return true;
}

//Draw after turn.move: repetition, EMPTY_MOVE_THRESHOLD rule or dead position (made: the move is already on the board)
bool IsDrawnGame(char id, char side, Turn turn, bool made) {
    if (TURN >= MAX_TURNS) return true;
    if (IsThreefoldRepetition(turn.key) || IsEmptyMoveRule(turn.move)) return true;
    if (made) return IsDeadPosition(id);

    char type = get_move_piece(turn.move), capture = get_move_capture(turn.move), promotion = get_move_promotion(turn.move);
    int source = get_move_source(turn.move), target = get_move_target(turn.move);
    MakeKnownMove(id, side, type, capture, promotion, source, target);
    bool dead = IsDeadPosition(id);
    ReverseMove(id, side, type, capture, promotion, source, target);
    return dead;
}

static inline void GenerateMoves(char id, int list_index, char side, MoveStack &stack) {
    int source, target, score;
    char capture;
    Int343 piece_set; Int343 moves;
    long move;
    
    //Tetras
    piece_set = globals[id].bitboards[tti(side, T)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetValidTetraMoves(id, side, source);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            move = encode_move(source, target, T, capture, IsPromotion(side, target), side);
            score = ScoreMove(id, list_index, move, side, T, capture, IsPromotion(side, target), target);
            stack.Add({move, score});
        }
    }

    //Dodecas
    piece_set = globals[id].bitboards[tti(side, D)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetValidDodecaMoves(id, side, source);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            move = encode_move(source, target, D, capture, 0, side);
            score = ScoreMove(id, list_index, move, side, D, capture, 0, target);
            stack.Add({move, score});
        }
    }

    //Octas
    piece_set = globals[id].bitboards[tti(side, O)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetOctaMoves(id, source);
        moves ^= (moves & globals[id].occupancies[side]);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            move = encode_move(source, target, O, capture, 0, side);
            score = ScoreMove(id, list_index, move, side, O, capture, 0, target);
            stack.Add({move, score});
        }
    }

    //Cubes
    piece_set = globals[id].bitboards[tti(side, C)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetCubeMoves(id, source);
        moves ^= (moves & globals[id].occupancies[side]);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            move = encode_move(source, target, C, capture, 0, side);
            score = ScoreMove(id, list_index, move, side, C, capture, 0, target);
            stack.Add({move, score});
        }
    }

    //Icosas
    piece_set = globals[id].bitboards[tti(side, I)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetOctaMoves(id, source) | GetCubeMoves(id, source);
        moves ^= (moves & globals[id].occupancies[side]);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            move = encode_move(source, target, I, capture, 0, side);
            score = ScoreMove(id, list_index, move, side, I, capture, 0, target);
            stack.Add({move, score});
        }
    }

    //Sphere
    source = BitScan(side, globals[id].bitboards[tti(side, S)]);
    moves = GetValidSphereMoves(id, side, source);
    while ((target = ForwardScanPop(&moves)) >= 0) {
        capture = GetCapture(id, side, target);
        move = encode_move(source, target, S, capture, 0, side);
        score = ScoreMove(id, list_index, move, side, S, capture, 0, target);
        stack.Add({move, score});
    }
}

static inline void GenerateCaptures(char id, int list_index, char side) {
    int source, target, score;
    char capture;
    Int343 piece_set; Int343 moves;

    //Tetras
    piece_set = globals[id].bitboards[tti(side, T)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetTetraCaptures(id, side, source);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            score = ScoreCapture(T, capture);
            globals[id].qstack[list_index].Add({encode_move(source, target, T, capture, IsPromotion(side, target), side), score});
        }
    }

    //Dodecas
    piece_set = globals[id].bitboards[tti(side, D)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetDodecaCaptures(id, side, source);
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            score = ScoreCapture(D, capture);
            globals[id].qstack[list_index].Add({encode_move(source, target, D, capture, 0, side), score});
        }
    }

    //Octas
    piece_set = globals[id].bitboards[tti(side, O)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetOctaMoves(id, source) & globals[id].occupancies[!side];
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            score = ScoreCapture(O, capture);
            globals[id].qstack[list_index].Add({encode_move(source, target, O, capture, 0, side), score});
        }
    }

    //Cubes
    piece_set = globals[id].bitboards[tti(side, C)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = GetCubeMoves(id, source) & globals[id].occupancies[!side];
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            score = ScoreCapture(C, capture);
            globals[id].qstack[list_index].Add({encode_move(source, target, C, capture, 0, side), score});
        }
    }

    //Icosas
    piece_set = globals[id].bitboards[tti(side, I)];
    while((source = ForwardScanPop(&piece_set)) >= 0) {
        moves = (GetOctaMoves(id, source) | GetCubeMoves(id, source)) & globals[id].occupancies[!side];
        while ((target = ForwardScanPop(&moves)) >= 0) {
            capture = GetCapture(id, side, target);
            score = ScoreCapture(I, capture);
            globals[id].qstack[list_index].Add({encode_move(source, target, I, capture, 0, side), score});
        }
    }

    //Sphere
    source = BitScan(side, globals[id].bitboards[tti(side, S)]);
    moves = GetSphereCaptures(id, side, source);
    while ((target = ForwardScanPop(&moves)) >= 0) {
        capture = GetCapture(id, side, target);
        score = ScoreCapture(S, capture);
        globals[id].qstack[list_index].Add({encode_move(source, target, S, capture, 0, side), score});
    }
}

/**********************************\
 ==================================
 
           Searching
 
 ==================================
\**********************************/
#define FullDepthMoves 4
#define ReductionLimit 2
#define MAX_TIME_LIMIT 3000000 //3 seconds

long long TIME_LIMIT = MAX_TIME_LIMIT;

long NODES_SEARCHED = 0; //GLOBAL
atomic<bool> TIMEOUT_STOPPED{false}; //GLOBAL
atomic<bool> ABORT_GAME{false};

//Testing Variables - used for monitoring performance
long long AVERAGE_SEARCH_TIME = 0; //Should get reset when the whole game ends. //GLOBAL
long long MAX_SEARCH_TIME = 0; //GLOBAL
int COMPLETED_DEPTH = 0; //DoneD of the last search

//Returns true if the game needs to be stopped.
inline bool StopGame(char id) {
    if (TIMEOUT_STOPPED || ABORT_GAME) return true;
    if ((globals[id].nodes_searched & 2047) != 0) return false;

    long long time_passed = GetTimePassed();
    if (time_passed > TIME_LIMIT) {
        TIMEOUT_STOPPED = true;
        return true;
    }

    return false;
}

void ClearTimeNodeValues() {
    NODES_SEARCHED = 0;
    TIMEOUT_STOPPED = false;
    ABORT_GAME = false;
}

//Late move reductions: grow with log(depth) * log(move number), one less on the main line
#define LMR_BASE 0.75
#define LMR_DIV 2.25
int LMR_TABLE[MAX_DEPTH+1][MAX_MOVE_COUNT_SIZE];

void InitReductions() {
    for (int d = 1; d <= MAX_DEPTH; d++)
        for (int m = 1; m < MAX_MOVE_COUNT_SIZE; m++)
            LMR_TABLE[d][m] = (int)(LMR_BASE + log((double)d) * log((double)m) / LMR_DIV);
}

#define FutilityMoveCount(improving, depth) (improving ? (9 + depth * depth) : (9 + depth * depth) / 2)

#define QCHECK_PLIES 2 // Quiescence plies that answer check with all moves

static inline int QSearch(char id, int ply_depth, int list_index, int ply, char side, U64 hash_key, int alpha, int beta);

static inline int QSearchEvasions(char id, int ply_depth, int list_index, int ply, char side, U64 hash_key, int alpha, int beta, long tt_move) {
    MoveStack &stack = globals[id].qstack[list_index];
    GenerateMoves(id, (ply < DEPTH) ? ply : DEPTH - 1, side, stack);
    MoveToFront(stack, tt_move);

    int sphere_source = GetSphereSource(id, side);
    int initial_alpha = alpha, legal_moves = 0;
    long best_move = 0;
    for (int i = 0; i < stack.count; i++) {
        long move = stack.moves[i].encoding;
        char type = get_move_piece(move), capture = get_move_capture(move), promotion = get_move_promotion(move);
        int source = get_move_source(move), target = get_move_target(move);

        MakeKnownMove(id, side, type, capture, promotion, source, target);
        if (IsInCheck(id, side, type, target, sphere_source)) {
            ReverseMove(id, side, type, capture, promotion, source, target);
            continue;
        }
        int score = -QSearch(id, ply_depth-1, list_index+1, ply+1, !side, MakeTTKey(hash_key, move), -beta, -alpha);
        ReverseMove(id, side, type, capture, promotion, source, target);
        legal_moves++;

        if (score >= beta) {
            WriteToHashTable(hash_key, 0, score, alpha, beta, move, ply);
            stack.Clear();
            return beta;
        }
        if (score > alpha) { alpha = score; best_move = move; }
    }
    stack.Clear();

    if (legal_moves == 0) return -MATE_VALUE + ply; //Checkmate
    WriteToHashTable(hash_key, 0, alpha, initial_alpha, beta, best_move, ply);
    return alpha;
}

static inline int QSearch(char id, int ply_depth, int list_index, int ply, char side, U64 hash_key, int alpha, int beta) {
    if (ABORT_GAME) return 0;
    if (IsDeadPosition(id)) return DRAW_VALUE;

    const bool PvNode = beta - alpha > 1;

    //Transposition Table Lookup (any depth will do here)
    const TTData tt = ProbeTT(hash_key, ply);
    if (!PvNode && tt.hit) {
        if (tt.flag == HASH_EXACT) return tt.score;
        if (tt.flag == HASH_ALPHA && tt.score <= alpha) return alpha;
        if (tt.flag == HASH_BETA && tt.score >= beta) return beta;
    }

    globals[id].nodes_searched++;

    //In check: no standing pat
    if (list_index < QCHECK_PLIES && IsInCheck(id, side, S, GetSphereSource(id, side), 0))
        return QSearchEvasions(id, ply_depth, list_index, ply, side, hash_key, alpha, beta, tt.move);

    int static_eval = Evaluation(id, side, true);

    if (TTImprovesEval(tt, static_eval)) static_eval = tt.score;

    if (ply_depth <= 0 || StopGame(id) || list_index >= QDEPTH) return static_eval;

    int initial_alpha = alpha;
    if (static_eval >= beta) {
        WriteToHashTable(hash_key, 0, static_eval, alpha, beta, 0, ply);
        return beta;
    }
    if (static_eval < alpha - 1000) return alpha;//Delta pruning
    if (static_eval > alpha) alpha = static_eval;

    GenerateCaptures(id, list_index, side);
    MoveToFront(globals[id].qstack[list_index], tt.move);
    
    char type, capture, promotion; int source, target; long move; U64 new_key;
    int sphere_source = GetSphereSource(id, side);
    int legal_moves = 0;
    int score = 0;
    long best_move = 0;
    for (int i = 0; i < globals[id].qstack[list_index].count; i++) {
        move = globals[id].qstack[list_index].moves[i].encoding;
        type = get_move_piece(move);
        capture = get_move_capture(move);
        source = get_move_source(move);
        target = get_move_target(move);
        promotion = get_move_promotion(move);

        //Move Count and Futility Pruning
        if (promotion == 0) {
            if (legal_moves > 9) continue; //standard is currently 6
            if (static_eval + material_score[capture] <= alpha) continue; //if static evaluation + material value is too low, then prune
            if (material_score[type] > material_score[capture] && See(id, side, type, capture, source, target) < 0) continue; //Losing capture
        }

        MakeKnownMove(id, side, type, capture, promotion, source, target);

        if (LeavesInCheck(id, side, type, source, target, sphere_source, list_index >= QCHECK_PLIES)) { //Check unknown past QCHECK_PLIES
            ReverseMove(id, side, type, capture, promotion, source, target);
            continue;
        }

        new_key = MakeTTKey(hash_key, move);

        score = -QSearch(id, ply_depth-1, list_index+1, ply+1, !side, new_key, -beta, -alpha);

        ReverseMove(id, side, type, capture, promotion, source, target);

        legal_moves++;

        if (score >= beta) {
            WriteToHashTable(hash_key, 0, score, alpha, beta, move, ply);
            globals[id].qstack[list_index].Clear();
            return beta;
        }

        if (score > alpha) {
            alpha = score;
            best_move = move;
            if (!PvNode) break; //In general, the best move won't go up in later (weaker) moves due to MVVLVA move ordering
        }
    }

    WriteToHashTable(hash_key, 0, alpha, initial_alpha, beta, best_move, ply);

    globals[id].qstack[list_index].Clear();
    return alpha;
}

static inline int SubSearch(const char id, const int ply_depth, const int list_index, const char side, const U64 hash_key, const bool CanDoNullMove, int alpha, int beta) {
     if (ABORT_GAME) return 0;
     if (IsDeadPosition(id)) return DRAW_VALUE;
     globals[id].path_keys[list_index] = hash_key;
     if (IsSearchRepetition(id, list_index, hash_key)) return DRAW_VALUE;
     if (ply_depth <= 0 || StopGame(id) || list_index >= DEPTH) return QSearch(id, QDEPTH, 0, list_index, side, hash_key, alpha, beta);

    //Set PV Length. This must occur here at the top.
    int ply = (list_index < DEPTH) ? list_index : DEPTH-1; 
    globals[id].pv_length[ply] = ply;
    const bool PvNode = beta - alpha > 1;

    //Transposition Table Lookup
    const TTData tt = ProbeTT(hash_key, list_index);
    if (!PvNode && tt.hit && tt.depth >= ply_depth) {
        if (tt.flag == HASH_EXACT) return tt.score;
        if (tt.flag == HASH_ALPHA && tt.score <= alpha) return alpha;
        if (tt.flag == HASH_BETA && tt.score >= beta) return beta;
    }

    globals[id].nodes_searched++;

    // Mate Distance Pruning
    if (alpha < -MATE_VALUE + list_index) alpha = -MATE_VALUE + list_index;
    if (beta > MATE_VALUE - list_index - 1) beta = MATE_VALUE - list_index - 1;
    if (alpha >= beta) return alpha;
    
    int sphere_source = GetSphereSource(id, side);
    bool in_check = is_block_attacked(id, sphere_source, !side);

    int static_eval = Evaluation(id, side, false);
    if (TTImprovesEval(tt, static_eval)) static_eval = tt.score;

    //improving = current static eval - static eval two turns ago
    bool improving = (static_eval - (list_index > 1 ? globals[id].mstack[list_index-2].static_eval : 0)) > 0;
    
    int score = 0; U64 new_key;

    if (!in_check && !PvNode) {
        //Razoring
        if (static_eval < alpha - 426 - 252 * ply_depth * ply_depth) { //Use 600 instead
            score = QSearch(id, QDEPTH, 0, list_index, side, hash_key, alpha - 1, alpha);
            if (score < alpha)
                return score;
        }

        //Futility Pruning
        if (ply_depth <= 4 &&
            static_eval - (165 * (ply_depth - improving)) - ((list_index > 0 ? globals[id].mstack[list_index-1].static_eval : 0) / 280) >= beta &&
            static_eval < 48000) {
            return static_eval;
        }

        //Null Move Pruning: only when ahead, and not with only tetras and the sphere left
        if (CanDoNullMove && ply_depth >= 3 && static_eval >= beta &&
            Count(globals[id].occupancies[side]) - Count(globals[id].bitboards[tti(side, T)]) > 1) {
            int nm_depth = ply_depth - 4 - ply_depth / 3;
            long null_move = EncodeNullMove(side);
            new_key = MakeNullMoveKey(hash_key);
            globals[id].mstack[list_index].move = null_move; //Store null move in stack
            globals[id].mstack[list_index].static_eval = static_eval; //Store static eval in stack
            score = -SubSearch(id, nm_depth, list_index+1, !side, new_key, false, -beta, -beta + 1);
            if (score >= beta) {
                globals[id].mstack[list_index].Clear();
                return beta;
            }
        }
    }

    GenerateMoves(id, list_index, side, globals[id].mstack[list_index]);
    MoveToFront(globals[id].mstack[list_index], tt.move);

    int initial_alpha = alpha;
    char type, capture, promotion; int source, target, legal_moves = 0; long move; 
    long best_move = 0;
    int futility_move_count = FutilityMoveCount(improving, ply_depth);
    int extensions = (in_check) ? 1 : 0;

    for (int i = 0; i < globals[id].mstack[list_index].count; i++) {
        move = globals[id].mstack[list_index].moves[i].encoding;
        capture = get_move_capture(move);
        type = get_move_piece(move);
        source = get_move_source(move);
        target = get_move_target(move);
        promotion = get_move_promotion(move);

        //Early Pruning
        if (!in_check && legal_moves > 0 && promotion == 0) {
            if (IsCapture(capture)) { //Futility pruning for captures
                if (!PvNode && ply_depth < 6 && (static_eval + material_score[capture] + (165 * (ply_depth + improving))) <= alpha) continue;
                if (!PvNode && globals[id].mstack[list_index].moves[i].score < -205 * ply_depth) continue; //prune bad SEE captures; //find a way to store this
            }
            else {
                if (!PvNode && legal_moves >= futility_move_count && type != T) continue; //Move count pruning; doesn't occur on the main line.
                if (!PvNode && ply_depth < 13 && static_eval + 103 + 138 * ply_depth <= alpha) continue;
            }
        }
        
        MakeKnownMove(id, side, type, capture, promotion, source, target);

        if (LeavesInCheck(id, side, type, source, target, sphere_source, in_check)) {
            ReverseMove(id, side, type, capture, promotion, source, target);
            continue;
        }

        new_key = MakeTTKey(hash_key, move);
        globals[id].mstack[list_index].move = move; //Store move in stack
        globals[id].mstack[list_index].static_eval = static_eval; //Store eval in stack
            
        if (legal_moves == 0) {//Do normal search on the first one
            score = -SubSearch(id, ply_depth - 1 + extensions, list_index+1, !side, new_key, true, -beta, -alpha);
        }
        else { //Late Move Reduction (LMR)
            int reduction = 0;
            if (!in_check &&
                legal_moves >= FullDepthMoves &&
                ply_depth >= ReductionLimit &&
                !IsCapture(capture) &&
                promotion == 0) {
                reduction = LMR_TABLE[ply_depth < MAX_DEPTH ? ply_depth : MAX_DEPTH][legal_moves] - PvNode;
                if (reduction < 1) reduction = (PvNode) ? 0 : 1;
                if (reduction > ply_depth - 1) reduction = ply_depth - 1;
            }

            if (reduction > 0)
                score = -SubSearch(id, ply_depth - 1 - reduction, list_index+1, !side, new_key, true, -alpha - 1, -alpha);
            else
                score = alpha + 1;

            // if found a better move during LMR then do PVS
            if (score > alpha) { // re-search at full depth but with narrowed bandwitdh
                score = -SubSearch(id, ply_depth - 1 + extensions, list_index+1, !side, new_key, true, -alpha - 1, -alpha);
                if ((score > alpha) && (score < beta))
                    score = -SubSearch(id, ply_depth - 1 + extensions, list_index+1, !side, new_key, true, -beta, -alpha);
            }
        }

        ReverseMove(id, side, type, capture, promotion, source, target);

        legal_moves++;

        if (score > alpha) {
            alpha = score;
            best_move = move;
            HandlePVMove(id, ply, move);

            if (score >= beta) {
                WriteToHashTable(hash_key, ply_depth, score, alpha, beta, move, list_index);

                if (!IsCapture(capture)) {
                    globals[id].killer_moves[1][list_index] = globals[id].killer_moves[0][list_index];
                    globals[id].killer_moves[0][list_index] = move;
                    globals[id].history_moves[tti(side, type)][target] += ply_depth * ply_depth;
                }

                globals[id].mstack[list_index].Clear();
                return beta;
            }
        }
    }

    globals[id].mstack[list_index].Clear();

    // we don't have any legal moves to make in the current postion, then return checkmate or stalemate
    if (legal_moves == 0)  {
        return (in_check) ? -MATE_VALUE + list_index : DRAW_VALUE;
    }

    WriteToHashTable(hash_key, ply_depth, alpha, initial_alpha, beta, best_move, list_index);

    return alpha;
}

//Easy picks a random move among those within this margin of the best, better ones likelier
#define EASY_MARGIN 150

// Searches the root moves in (alpha, beta) and returns the best score
static inline int RootSearch(char id, int ply_depth, char side, int alpha, int beta) {
    globals[id].total_depth = ply_depth;
    globals[id].search_result.search_depth = ply_depth;

    int score = 0;
    char type, capture, promotion; int source, target; long move; U64 hash_key; 
    U64 start_key = BuildTranspositionKey(side);
    int list_index = 0;
    globals[id].path_keys[0] = start_key;
    int sphere_source = GetSphereSource(id, side);
    bool in_check = is_block_attacked(id, sphere_source, !side);
    int static_eval = Evaluation(id, side, false);
    Move *root_moves = globals[id].root_moves;

    globals[id].pv_length[0] = 0;

    //Root moves are generated once per search
    if (globals[id].root_count < 0) {
        globals[id].root_count = 0;
        GenerateMoves(id, list_index, side, globals[id].mstack[list_index]);
        for (int i = 0; i < globals[id].mstack[list_index].count; i++) {
            move = globals[id].mstack[list_index].moves[i].encoding;
            source = get_move_source(move);
            target = get_move_target(move);
            type = get_move_piece(move);
            capture = get_move_capture(move);
            promotion = get_move_promotion(move);

            MakeKnownMove(id, side, type, capture, promotion, source, target);
            if (!IsInCheck(id, side, type, target, sphere_source))
                root_moves[globals[id].root_count++] = globals[id].mstack[list_index].moves[i];
            ReverseMove(id, side, type, capture, promotion, source, target);
        }
        globals[id].mstack[list_index].Clear();
    }

    if (globals[id].root_count == 0) { // No legal moves
        globals[id].search_result.flag = (in_check) ? CHECKMATE : STALEMATE;
        return in_check ? -MATE_VALUE : DRAW_VALUE;
    }

    int best_index = -1;
    for (int i = 0; i < globals[id].root_count; i++) {
        move = root_moves[i].encoding;
        source = get_move_source(move);
        target = get_move_target(move);
        type = get_move_piece(move);
        capture = get_move_capture(move);
        promotion = get_move_promotion(move);

        MakeKnownMove(id, side, type, capture, promotion, source, target);

        hash_key = MakeTTKey(start_key, move);
        globals[id].mstack[list_index].move = move;
        globals[id].mstack[list_index].static_eval = static_eval;

        //Easy widens the window by its margin, so every move close to the best gets an exact score
        int lower = (DIFFICULTY == EASY && alpha > -INF) ? alpha - EASY_MARGIN : alpha;
        if (!IsRepeated(hash_key))
            score = -SubSearch(id, ply_depth-1, list_index+1, !side, hash_key, true, -beta, -lower);
        else
            score = (DIFFICULTY == EASY) ? -INF : alpha;
        root_moves[i].score = score;

        ReverseMove(id, side, type, capture, promotion, source, target);

        if (score > alpha) {
            alpha = score;
            best_index = i;

            HandlePVMove(id, 0, move);

            globals[id].search_result.final_move = move;
            globals[id].search_result.final_score = score;
            globals[id].search_result.final_hash_key = hash_key;
            globals[id].search_result.flag = FOUND_MOVE;

            if (score >= beta) break; // Fail high: the caller widens the window
        }
    }

    //Best move first for the next iteration (the others keep their order)
    if (best_index > 0) {
        Move best = root_moves[best_index];
        for (int j = best_index; j > 0; j--) root_moves[j] = root_moves[j - 1];
        root_moves[0] = best;
    }

    globals[id].mstack[list_index].Clear();

    if (IsDrawnGame(id, side, {globals[id].search_result.final_hash_key, globals[id].search_result.final_move}, false))
        globals[id].search_result.flag = DRAW_GAME;
    else
        globals[id].search_result.flag = FOUND_MOVE;

    return alpha;
}

#define ASPIRATION_DEPTH 4  // Use aspiration windows from this depth on
#define ASPIRATION_DELTA 30 // Initial half-width of the window

// All threads deepen from depth 1 and share the table; helpers skip depths to spread out
static const int SkipSize[]  = { 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4 };
static const int SkipPhase[] = { 0, 1, 0, 1, 2, 3, 0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 4, 5, 6, 7 };

static inline void Negamax(char id, int ply_depth, char side) {
    int previous_score = 0;
    bool has_previous_score = false;
    long previous_move = 0;
    int stable_depths = 0;
    
    for (int current_depth = 1; current_depth <= ply_depth; current_depth++) {
        if (StopGame(id))
            break;

        if (id > 0 && current_depth > 1 && current_depth < ply_depth) {
            int i = (id - 1) % 20;
            if (((current_depth + TURN + SkipPhase[i]) / SkipSize[i]) % 2) continue;
        }

        //Aspiration window; full window after 3 fails
        int delta = ASPIRATION_DELTA;
        int fails = 0;
        int alpha = -INF, beta = INF;
        if (has_previous_score && current_depth >= ASPIRATION_DEPTH && abs(previous_score) < MATE_BOUND) {
            alpha = MaxValue(previous_score - delta, -INF);
            beta = (previous_score + delta < INF) ? previous_score + delta : INF;
        }

        while (true) {
            int score = RootSearch(id, current_depth, side, alpha, beta);
            if (TIMEOUT_STOPPED || ABORT_GAME || globals[id].root_count == 0) break;

            if (score <= alpha && alpha > -INF) {
                beta = (alpha + beta) / 2;
                alpha = MaxValue(score - delta, -INF);
            }
            else if (score >= beta && beta < INF) {
                beta = (score + delta < INF) ? score + delta : INF;
            }
            else {
                previous_score = score;
                has_previous_score = true;
                globals[id].search_result.completed_depth = current_depth;
                globals[id].completed_result = globals[id].search_result;

                //Main thread stops after a finished depth: at once on a single legal move, past 1/3 of the time if the best move held for 2 depths, else past 1/2
                if (id == 0) {
                    long move = globals[id].search_result.final_move;
                    stable_depths = (move == previous_move) ? stable_depths + 1 : 1;
                    previous_move = move;
                    if (globals[id].root_count == 1 || GetTimePassed() > (stable_depths >= 2 ? TIME_LIMIT / 3 : TIME_LIMIT / 2))
                        TIMEOUT_STOPPED = true;
                }
                break;
            }

            delta += delta / 2;
            if (++fails >= 3) { alpha = -INF; beta = INF; }
        }

        if (globals[id].root_count == 0) break; // Checkmate or stalemate
    }
}

static mt19937 random_generator(random_device{}());

static SearchResult PickEasyMove(char side, SearchResult result) {
    Move *root_moves = globals[0].root_moves;
    int count = globals[0].root_count, best = -INF, total = 0;
    for (int i = 0; i < count; i++) best = MaxValue(best, root_moves[i].score);
    if (best == -INF) return result;
    for (int i = 0; i < count; i++)
        if (root_moves[i].score > best - EASY_MARGIN) total += root_moves[i].score - best + EASY_MARGIN;

    int pick = random_generator() % total, i = 0;
    for (; i < count; i++) {
        if (root_moves[i].score <= best - EASY_MARGIN) continue;
        pick -= root_moves[i].score - best + EASY_MARGIN;
        if (pick < 0) break;
    }

    result.final_move = root_moves[i].encoding;
    result.final_score = root_moves[i].score;
    result.final_hash_key = MakeTTKey(BuildTranspositionKey(side), result.final_move);
    result.flag = IsDrawnGame(0, side, {result.final_hash_key, result.final_move}, false) ? DRAW_GAME : FOUND_MOVE;
    return result;
}

static inline SearchResult FindBestMove(char side) {
    StartTimer();

    SearchResult best_result;

    //Easy searches 2 plies, Normal 4, both on one thread; Hard has no depth limit
    size_t thread_count = (DIFFICULTY == HARD) ? THREAD_COUNT : 1;
    int ply_depth = (DIFFICULTY == EASY) ? 2 : (DIFFICULTY == NORMAL) ? 4 : DEPTH;

    vector<thread> threads;
    threads.reserve(thread_count);

    bool IsEndGame = Count(Occupancies[both]) <= 40;

    NewSearchTranspositionTable();

    //Reset global values
    for (int id = 0; id < thread_count; id++) {
        globals[id].CleanAndBuild(id, IsEndGame);
    }
    char mopup = IsEndGame ? MopUpSide(0) : both;
    for (int id = 0; id < thread_count; id++) globals[id].mopup = mopup;
    FindRepeatedKeys(BuildTranspositionKey(side));

    //Generate Threads
    for (int id = 0; id < thread_count; id++) {
        threads.emplace_back([id, ply_depth, side]{
            Negamax(id, ply_depth, side);
        });
    }


    for (int id = 0; id < thread_count; id++) {
        threads[id].join();
    }

    //Checkmate or stalemate
    if (globals[0].root_count == 0) {
        for (int id = 0; id < thread_count; id++) NODES_SEARCHED += globals[id].nodes_searched;
        COMPLETED_DEPTH = 0;
        return globals[0].search_result;
    }

    //Deepest completed iteration wins; higher score breaks ties
    int best_id = -1, started_depth = 0;
    for (int id = 0; id < thread_count; id++) {
        NODES_SEARCHED += globals[id].nodes_searched;
        if (globals[id].search_result.search_depth > started_depth) started_depth = globals[id].search_result.search_depth;

        const SearchResult &result = globals[id].completed_result;
        if (result.flag == NO_MOVE) continue;
        if (best_id < 0 || result.completed_depth > best_result.completed_depth ||
            (result.completed_depth == best_result.completed_depth && result.final_score > best_result.final_score)) {
            best_result = result;
            best_id = id;
        }
    }

    //No iteration completed: use the partial result
    if (best_id < 0) best_result = globals[0].search_result;

    if (DIFFICULTY == EASY && best_id >= 0) best_result = PickEasyMove(side, best_result);

    best_result.search_depth = started_depth; //SrchD
    COMPLETED_DEPTH = best_result.completed_depth;
    return best_result;
}

void UpdateTurnValues(Turn turn) {
    //Switch sides and readjust key variables
    AddToTurnList(turn);
    SIDE = !SIDE;
    ClearTimeNodeValues();
}

void ClearMiscTables() {
    for (int i = 0; i < MAX_TURNS; i++) TurnList[i] = {0, 0};
}

// init all variables
void init_variables()
{   //TODO: Separate the static variables from the new_game variables

    //Static variables
    init_attacks();
    init_rays_directions_edges();
    init_random_keys();
    InitReductions();

    //New Game Variables
    ClearTranspositionTable();
    ClearMiscTables();
    ClearTimeNodeValues();

    //Testing Variables
    AVERAGE_SEARCH_TIME = 0;
    MAX_SEARCH_TIME = 0;

    //In Game Turn counter
    TURN = 0;
}


/**********************************\
 ==================================
 
        User Interaction
 
 ==================================
\**********************************/

void PrintEndGameMetrics() {
    AVERAGE_SEARCH_TIME = (TURN > 0) ? AVERAGE_SEARCH_TIME / TURN : 0;

    printf("TurnCount=%d\n", TURN);
    printf("WhitePieces=%d\n", Count(Occupancies[white]));
    printf("BlackPieces=%d\n", Count(Occupancies[black]));
    printf("TotalPieces=%d\n", Count(Occupancies[both]));
    printf("AverageSearchTime=%s\n", GetTimeStampString(AVERAGE_SEARCH_TIME).c_str());
    printf("MaxSearchTime=%s\n", GetTimeStampString(MAX_SEARCH_TIME).c_str());
}

void PrintTitle() {
    cout << "=========================================================================================================\n" <<
            "*********************************************************************************************************\n\n" <<
            "\t\t\t\t\t      STARCHESS\n\n" <<
            "=========================================================================================================\n" <<
            "*********************************************************************************************************\n";
    cout << "Depth = " << DEPTH << " | QDepth = " << QDEPTH << "\t";
    cout << "Thread Count = " << THREAD_COUNT << "\t";
    cout << "Timeout = " << GetTimeStampString(TIME_LIMIT) << "\n";
}

//Used by UI and SelfPlay
//Directly alters the global bitboards
inline void MakeRealMove(Turn turn) {
    char side = get_move_side(turn.move);
    char attacker = get_move_piece(turn.move);
    char capture = get_move_capture(turn.move);
    int source = get_move_source(turn.move);
    int target = get_move_target(turn.move);

    if (attacker != T || !IsPromotion(side, target)) {
        PopBit(Bitboards[tti(side, attacker)], source);
        SetBit(Bitboards[tti(side, attacker)], target);
    }
    else {
        PopBit(Bitboards[tti(side, T)], source); //Remove tetra from side at source
        SetBit(Bitboards[tti(side, I)], target); //Add icosa to side at target
    }
    
    PopBit(Occupancies[side], source);
    SetBit(Occupancies[side], target);
    PopBit(Occupancies[both], source);
    SetBit(Occupancies[both], target);

    if (IsCapture(capture)) {
        PopBit(Bitboards[tti(!side, capture)], target);
        PopBit(Occupancies[!side], target);
    }

    UpdateTurnValues(turn);
}

void SelfPlay() {
    string response;
    long long search_time;
    bool is_continuous = false;
    bool log_only = false;
    bool log_timed = false;
    int log_counter = 0;
    int log_max = 0;
    int board_every = 0; //logrun: board printed every n turns
    int board_counter = 0;

    SearchResult search_result;
    char type, capture, promotion, side; int source, target;
    bool new_game = false;

    PrintTitle();

    init_variables();
    init_bitboards((char *)START_POSITION);

    while (true) {
        if (log_timed) {
            log_counter++;
            if (log_counter >= log_max) {log_timed = false; is_continuous = false; log_max = 0;}
        }

        if (!log_only && !log_timed && !new_game) {
            print_full_board_horizontal(TURN+1, SIDE, Bitboards);
        }

        response = "";
        if (!is_continuous) {
            cout << ">> ";
            getline(cin, response);
        }
        
        if (!response.compare("exit")) break;
        if (!response.compare("-l")) log_only = true; //Makes only the log line show
        if (!response.compare("-a")) log_only = false; //Makes only the log line show
        if (!response.compare("continuous")) is_continuous = 1; //Makes the game keep going without my input
        if (!response.compare("log") || !response.compare("continuous -l")) {is_continuous = true; log_only = true; log_timed = false;}
        if (!response.compare("log20")) {
            log_only = false;
            log_timed = true;
            log_max = 20;
            log_counter = 0;
            is_continuous = true;
        }
        if (!response.compare(0, 6, "logrun")) { //logrun <n>: log to the end of the game, board every n turns
            board_every = (response.size() > 6) ? atoi(response.c_str() + 6) : 10;
            if (board_every < 1) board_every = 10;
            board_counter = 0;
            log_only = true;
            log_timed = false;
            is_continuous = true;
        }

        if (!response.compare("new") || new_game) {
            init_variables();
            init_bitboards((char *)START_POSITION);
            new_game = false;
            printf("\nNEW GAME\n");
            continue;
        }

        if (!log_only && !log_timed) printf(">> Generating Moves for %s...\n", (SIDE) ? "BLACK" : "WHITE" );

        search_result = FindBestMove(SIDE);

        source = get_move_source(search_result.final_move);
        target = get_move_target(search_result.final_move);
        type = get_move_piece(search_result.final_move);
        capture = get_move_capture(search_result.final_move);
        promotion = get_move_promotion(search_result.final_move);
        side = get_move_side(search_result.final_move);

        //Get length of search, for testing purposes
        search_time = GetTimePassed();
        AVERAGE_SEARCH_TIME += search_time;

        if (search_time > MAX_SEARCH_TIME) MAX_SEARCH_TIME = search_time;

        if (search_result.flag == CHECKMATE || 
            search_result.flag == STALEMATE ||
            search_result.flag == DRAW_GAME) {

            if (board_every) {
                print_full_board_horizontal(TURN+1, SIDE, Bitboards);
                board_every = 0;
                log_only = false;
            }

            cout << "****************************\n" <<
                    "============================\n";

            if (search_result.flag == CHECKMATE) {
                printf("CHECKMATE!\n");
                if (SIDE == white) printf("BLACK WON!\n");
                else printf("WHITE WON!\n");
            }
            else if (search_result.flag == STALEMATE) {
                printf("STALEMATE!\nGAME OVER!\n");
            }
            else {
                printf("DRAW!\nGAME OVER!\n");
            }

            PrintEndGameMetrics();
            cout << "============================\n" <<
                    "****************************\n";

            is_continuous = 0;
            new_game = true;
        }
        else {
            //Print out testing/logging info
            if (!log_only && !log_timed) printf(">> %s %s %d to %d\n", (SIDE) ? "BLACK" : "WHITE", asciiToString(type).c_str(), source, target);

            printf("[%d|SrchD=%d|DoneD=%d|%s|Type=%c|Src=%d|Trg=%d|Cap=%c|Score=%d|Thd=%d|PceCnt=%d|Nodes=%ld|Time=%s]\n",
                    TURN, search_result.search_depth, COMPLETED_DEPTH, (side) ? "B" : "W", ascii_pieces[type], source, target, 
                    (IsCapture(capture)) ? ascii_pieces[capture] : 'X', search_result.final_score, search_result.thread_id, 
                    Count(Occupancies[both]), NODES_SEARCHED, GetTimeStampString(search_time).c_str());

            //Make the move just searched, if not a checkmate/stalemate
            MakeRealMove({search_result.final_hash_key, search_result.final_move});

            if (board_every && ++board_counter >= board_every) {
                print_full_board_horizontal(TURN+1, SIDE, Bitboards);
                board_counter = 0;
            }
        }
    }
}

/**********************************\
 ==================================

            Benchmark

 ==================================
\**********************************/

/*
* Measures the search on a fixed set of positions, so runs can be compared before and after a change.
*
*   ./bin/starchess-release bench                     default suite (fixed depth, then fixed time with 1 and 8 threads)
*   ./bin/starchess-release bench depth <d> [threads] search every position to depth d (no time limit)
*   ./bin/starchess-release bench time <ms> [threads] search every position for ms milliseconds
*   add a .txt path as the last argument to use another file, e.g. bench time 4000 8 bench/tactical.txt
*   ./bin/starchess-release benchgen                  rebuild bench/positions.txt (only when the start position changes)
*
* Fixed depth with 1 thread is deterministic: the same build gives the same nodes and moves every run.
* Fixed time shows what the game gets (4 s on 8 threads), but varies a little between runs.
*/

#define BENCH_FILE "bench/positions.txt"
string bench_file = BENCH_FILE;
#define BENCH_DEFAULT_DEPTH 6
#define BENCH_DEFAULT_TIME_MS 4000

// Writes the board as a FEN (343 squares, then " w" or " b")
string GetFen() {
    string fen;
    for (int block = 0; block < 343; block++) {
        char square = '0';
        for (int piece = T; piece <= s; piece++) {
            if (GetBit(Bitboards[piece], block)) { square = ascii_pieces[piece]; break; }
        }
        fen += square;
    }
    fen += (SIDE == white) ? " w" : " b";
    return fen;
}

struct BenchPosition {
    string name;
    string fen;
};

vector<BenchPosition> ReadBenchPositions() {
    vector<BenchPosition> positions;
    FILE *file = fopen(bench_file.c_str(), "r");
    if (!file) return positions;

    char line[1024];
    while (fgets(line, sizeof(line), file)) {
        string text(line);
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (text.empty() || text[0] == '#') continue;

        size_t bar = text.find('|');
        if (bar == string::npos || text.size() - bar - 1 != 345) continue; // 343 squares + " w"
        positions.push_back({text.substr(0, bar), text.substr(bar + 1)});
    }
    fclose(file);
    return positions;
}

// Plays fixed-depth self-play games and saves positions from each phase
// from whichever games get there first.
void GenerateBenchPositions() {
    const int sample_turns[] = {0, 4, 10, 20, 35, 50, 70, 90, 120, 150};
    const int sample_count = sizeof(sample_turns) / sizeof(sample_turns[0]);
    const int piece_targets[] = {40, 25, 15};
    const int target_count = sizeof(piece_targets) / sizeof(piece_targets[0]);
    const int game_depths[] = {4, 3};
    const int game_count = sizeof(game_depths) / sizeof(game_depths[0]);

    THREAD_COUNT = 1;
    TIME_LIMIT = 600000000; // 10 minutes: never reached at these depths

    FILE *file = fopen(BENCH_FILE, "w");
    if (!file) { printf("Could not write %s (run from the repo root)\n", BENCH_FILE); return; }
    fprintf(file, "# Starchess benchmark positions: name|fen\n");
    fprintf(file, "# From deterministic self-play games (1 thread, fixed depth). Regenerate only if the start position changes.\n");

    int saved = 0, next_sample = 0, next_target = 0;
    for (int game = 0; game < game_count && next_target < target_count; game++) {
        DEPTH = game_depths[game];
        init_variables();
        init_bitboards((char *)START_POSITION);

        while (TURN < MAX_TURNS) {
            int pieces = Count(Occupancies[both]);
            if (game == 0 && next_sample < sample_count && TURN == sample_turns[next_sample]) {
                fprintf(file, "turn%03d-%dpcs|%s\n", TURN, pieces, GetFen().c_str());
                printf("Saved game %d turn %d (%d pieces)\n", game + 1, TURN, pieces);
                next_sample++; saved++;
            }
            if (next_target < target_count && pieces <= piece_targets[next_target]) {
                fprintf(file, "end%02d-%dpcs|%s\n", piece_targets[next_target], pieces, GetFen().c_str());
                printf("Saved game %d turn %d (%d pieces)\n", game + 1, TURN, pieces);
                next_target++; saved++;
                if (next_target >= target_count) break;
            }

            ClearTimeNodeValues();
            SearchResult result = FindBestMove(SIDE);
            if (result.flag != FOUND_MOVE) break;
            MakeRealMove({result.final_hash_key, result.final_move});
        }
        printf("Game %d (depth %d) ended at turn %d with %d pieces\n", game + 1, DEPTH, TURN, Count(Occupancies[both]));
    }

    fclose(file);
    printf("Wrote %d positions to %s\n", saved, BENCH_FILE);
}

// Searches each bench position and prints one line per position
void RunBench(int depth, long long time_limit_ms, int threads) {
    vector<BenchPosition> positions = ReadBenchPositions();
    if (positions.empty()) { printf("No positions in %s (run from the repo root, or run benchgen)\n", bench_file.c_str()); return; }

    DEPTH = depth;
    THREAD_COUNT = threads;
    TIME_LIMIT = time_limit_ms * 1000;

    if (time_limit_ms >= 600000) printf("\n== Bench: depth %d, %d thread(s), no time limit ==\n", depth, threads);
    else printf("\n== Bench: %lld ms, %d thread(s), max depth %d ==\n", time_limit_ms, threads, depth);
    printf("%-16s %4s %8s %8s %12s %10s %9s  %-14s %6s\n", "position", "pcs", "started", "complete", "nodes", "nodes/s", "time", "move", "score");

    long long total_nodes = 0, total_time = 0;
    int total_completed = 0, min_completed = 1000, max_completed = 0;

    for (const BenchPosition &position : positions) {
        init_variables();
        init_bitboards((char *)position.fen.c_str());
        ClearTimeNodeValues();

        SearchResult result = FindBestMove(SIDE);
        long long elapsed = GetTimePassed();

        long move = result.final_move;
        char type = get_move_piece(move);
        char capture = get_move_capture(move);
        char move_text[32];
        if (result.flag == FOUND_MOVE)
            snprintf(move_text, sizeof(move_text), "%c%d-%d%s%c", ascii_pieces[type], (int)get_move_source(move), (int)get_move_target(move),
                     IsCapture(capture) ? "x" : "", IsCapture(capture) ? ascii_pieces[capture] : ' ');
        else
            snprintf(move_text, sizeof(move_text), "flag=%d", result.flag);

        long long nps = (elapsed > 0) ? (long long)NODES_SEARCHED * 1000000 / elapsed : 0;
        printf("%-16s %4d %8d %8d %12ld %10lld %8.2fs  %-14s %6d\n", position.name.c_str(), Count(Occupancies[both]),
               result.search_depth, COMPLETED_DEPTH, NODES_SEARCHED, nps, elapsed / 1000000.0, move_text, result.final_score);

        total_nodes += NODES_SEARCHED;
        total_time += elapsed;
        total_completed += COMPLETED_DEPTH;
        if (COMPLETED_DEPTH < min_completed) min_completed = COMPLETED_DEPTH;
        if (COMPLETED_DEPTH > max_completed) max_completed = COMPLETED_DEPTH;
    }

    long long total_nps = (total_time > 0) ? total_nodes * 1000000 / total_time : 0;
    printf("TOTAL: completed depth avg %.1f (min %d, max %d) | nodes %lld | nodes/s %lld | time %.2fs\n",
           (double)total_completed / positions.size(), min_completed, max_completed, total_nodes, total_nps, total_time / 1000000.0);
}

// Checks incremental keys against keys rebuilt from the board
void RunKeyTest() {
    THREAD_COUNT = 1;
    DEPTH = 2;
    TIME_LIMIT = 600000000;
    int checked = 0, failures = 0, captures = 0, promotions = 0, games = 0;

    for (int game = 0; game < 2; game++) {
        DEPTH = 2 + game;
        init_variables();
        init_bitboards((char *)START_POSITION);
        games++;

        while (TURN < MAX_TURNS) {
            U64 before = BuildTranspositionKey(SIDE);
            if (MakeNullMoveKey(before) != BuildTranspositionKey(!SIDE)) { failures++; printf("Null-move key mismatch at turn %d\n", TURN); }

            ClearTimeNodeValues();
            SearchResult result = FindBestMove(SIDE);
            if (result.flag != FOUND_MOVE) break;

            long move = result.final_move;
            U64 incremental = MakeTTKey(before, move);
            MakeRealMove({incremental, move});
            U64 rebuilt = BuildTranspositionKey(SIDE);

            checked++;
            if (IsCapture(get_move_capture(move))) captures++;
            if (get_move_promotion(move)) promotions++;
            if (incremental != rebuilt) {
                failures++;
                printf("Key mismatch at turn %d: move %c%d-%d capture=%d promotion=%d\n", TURN, ascii_pieces[get_move_piece(move)],
                       (int)get_move_source(move), (int)get_move_target(move), (int)get_move_capture(move), (int)get_move_promotion(move));
            }
        }
    }

    printf("Key test: %d games, %d moves (%d captures, %d promotions), %d mismatches -> %s\n",
           games, checked, captures, promotions, failures, failures == 0 ? "PASS" : "FAIL");
}

// Plays one move for tools/match.py: move <ms> <threads> <fen> <w|b> [history file of earlier FENs]
// Prints "RESULT <flag> <score> <completed depth> <new fen>"
void RunMoveCommand(int argc, char **argv) {
    if (argc < 6) { printf("Usage: move <ms> <threads> <fen> <w|b> [history] [level 0-2]\n"); return; }
    if (argc >= 8) DIFFICULTY = atoi(argv[7]);
    string fen = string(argv[4]) + " " + argv[5];
    THREAD_COUNT = MaxValue(atoi(argv[3]), 1);
    if (THREAD_COUNT > MAX_THREADS) THREAD_COUNT = MAX_THREADS;
    TIME_LIMIT = atoll(argv[2]) * 1000;
    DEPTH = MAX_DEPTH;

    init_variables();
    if (argc >= 7) {
        FILE *file = fopen(argv[6], "r");
        char line[1024];
        while (file && fgets(line, sizeof(line), file)) {
            string text(line);
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            if (text.size() != 345) continue;
            init_bitboards((char *)text.c_str());
            AddToTurnList({BuildTranspositionKey(SIDE), 0});
        }
        if (file) fclose(file);
    }
    init_bitboards((char *)fen.c_str());
    ClearTimeNodeValues();
    SearchResult result = FindBestMove(SIDE);
    if (result.flag == FOUND_MOVE) MakeRealMove({result.final_hash_key, result.final_move});
    printf("RESULT %d %d %d %s\n", result.flag, result.final_score, COMPLETED_DEPTH, GetFen().c_str());
}

void RunBenchCommand(int argc, char **argv) {
    //Optional position file
    if (argc >= 3 && string(argv[argc - 1]).find(".txt") != string::npos) {
        bench_file = argv[argc - 1];
        argc--;
    }
    if (argc >= 3) {
        string mode = argv[2];
        int value = (argc >= 4) ? atoi(argv[3]) : 0;
        int threads = (argc >= 5) ? atoi(argv[4]) : 1;
        if (threads < 1) threads = 1;
        if (threads > MAX_THREADS) threads = MAX_THREADS;

        if (mode == "depth" && value >= 1 && value <= MAX_DEPTH) { RunBench(value, 600000, threads); return; }
        if (mode == "time" && value > 0) { RunBench(MAX_DEPTH, value, threads); return; }
        printf("Usage: bench [depth <1-%d> [threads] | time <ms> [threads]]\n", MAX_DEPTH);
        return;
    }

    RunBench(BENCH_DEFAULT_DEPTH, 600000, 1);
    RunBench(MAX_DEPTH, BENCH_DEFAULT_TIME_MS, 1);
    RunBench(MAX_DEPTH, BENCH_DEFAULT_TIME_MS, MAX_THREADS);
}

/**********************************\
 ==================================
 
        Unity Library
 
 ==================================
\**********************************/

//Helper variable for transfering bits from here to Unity engine.
//We can't port Int343 values directly, so we need a helper to grab the indivdual 64 bit long values
Int343 BB_VALUE; 

/*
** Helper method for the C# Dll Methods
** The global[id] value is set so that methods can be called smoothly
*/
void SetGlobalBitBoards() {
    for (int i = 0; i < 12; i++) globals[0].bitboards[i] = Bitboards[i];
    for (int i = 0; i < 3; i++) globals[0].occupancies[i] = Occupancies[i];
}

bool is_sphere_in_check(char side) {
    int sphere_source = GetSphereSource(0, side);
    return IsInCheck(0, side, S, sphere_source, 0);
}

bool is_legal_move(int side, int type, int source, int target) {
    int capture = GetCapture(0, side, target);
    MakeKnownMove(0, side, type, capture, 0, source, target);
    bool is_legal = !is_sphere_in_check(side);
    ReverseMove(0, side, type, capture, 0, source, target);
    return is_legal;
}

Int343 get_legal_moves(int type, int side, int block) {
    Int343 attacks;

    if (type == T)
        attacks = GetValidTetraMoves(0, side, block);
    else if (type == D)
        attacks = GetValidDodecaMoves(0, side, block);
    else if (type == O) {
        attacks = GetOctaMoves(0, block);
        attacks ^= (attacks & globals[0].occupancies[side]);
    }
    else if (type == C) {
        attacks = GetCubeMoves(0, block);
        attacks ^= (attacks & globals[0].occupancies[side]);
    }
    else if (type == I) {
        attacks = GetOctaMoves(0, block) | GetCubeMoves(0, block);
        attacks ^= (attacks & globals[0].occupancies[side]);
    }
    else if (type == S)
        attacks = GetValidSphereMoves(0, side, block);
    else 
        attacks = GetValidTetraMoves(0, side, block);

    Int343 legal_moves = attacks;

    int target;
    while((target = ForwardScanPop(&attacks)) >= 0) {
        if (!is_legal_move(side, type, block, target)) {
            PopBit(legal_moves, target);
        }
    }

    return legal_moves;
}

#define DllExport __attribute__(( visibility("default")))
extern "C"
{
    //Also sets the start position, so AddToTurnList can replay a saved game's moves
    DllExport void InitVariables() {
        init_variables();
        init_bitboards((char *)START_POSITION);
    }

    DllExport void InitStartPosition(char * fen) {
        init_bitboards(fen);
    }

    DllExport void MakeBBMove(int side, int type, int source, int target) {
        SetGlobalBitBoards();

        char promotion = type == T && IsPromotion(side, target);
        char capture = GetCapture(0, side, target);
        long move = encode_move(source, target, type, capture, promotion, side);
        U64 move_key = MakeTTKey(BuildTranspositionKey(side), move);
        Turn turn = {move_key, move};

        MakeRealMove(turn);
    }

    DllExport int32_t Search(int side) {
        ClearTimeNodeValues();
        
        SearchResult search_result = FindBestMove(side);
        if (search_result.flag == CHECKMATE) return CHECKMATE;
        else if (search_result.flag == STALEMATE) return STALEMATE;
        else if (search_result.flag == DRAW_GAME) return DRAW_GAME;
        
        return search_result.final_move;
    }

    DllExport int CountPieces(int side, int type) {
        return Count(Bitboards[tti(side, type)]);
    }

    DllExport int GetMaxDepth() {
        return MAX_DEPTH;
    }

    DllExport int GetSearchDepth() {
        return DEPTH;
    }

    DllExport int GetMaxQDepth() {
        return MAX_QDEPTH;
    }

    DllExport int GetQDepth() {
        return QDEPTH;
    }

    DllExport void SetDepths(int depth, int qdepth) {
        DEPTH = depth;
        QDEPTH = qdepth;
    }

    DllExport size_t GetThreadCount() {
        return THREAD_COUNT;
    }

    //0 Easy, 1 Normal, 2 Hard
    DllExport void SetDifficulty(int level) {
        if (level >= EASY && level <= HARD) DIFFICULTY = level;
    }

    DllExport void SetThreadCount(size_t thread_count) {
        THREAD_COUNT = (thread_count <= MAX_THREADS) ? thread_count : MAX_THREADS;
    }


    DllExport U64 GetBitboard(int side, int type, int index) {
        if (index >= 6 || type >= 6) return 0ULL;
        return GetBitsU64(Bitboards[tti(side, type)], index);
    }

    DllExport U64 GetOccupancies(int side, int index) {
        if (side >= 3 || index >= 6) return 0ULL;
        return GetBitsU64(Occupancies[side], index);
    }

    DllExport int GetBBCapture(int side, int target) {
        SetGlobalBitBoards();
        return GetCapture(0, side, target);
    }

    DllExport bool IsSphereInCheck(int side) {
        SetGlobalBitBoards();
        return is_sphere_in_check(side);
    }

    //Gets all possible legal moves
    DllExport int CountLegalMoves(int side) {
        SetGlobalBitBoards();

        Int343 piece_set; Int343 moves;
        int source; int total = 0;

        for (int type = T; type <= S; type++) {
            piece_set = globals[0].bitboards[tti(side, type)];
            while((source = ForwardScanPop(&piece_set)) >= 0) {
                total += Count(get_legal_moves(type, side, source));
            }
        }

        return total;
    }

    DllExport bool CheckDrawnGame() {
        if (TURN <= 0) return false;

        TURN--; //Hack to get the last turn and allow the IsDrawnGame methods to work.
        Turn last_turn = TurnList[TURN];
        SetGlobalBitBoards();
        bool is_draw = IsDrawnGame(0, 0, last_turn, true);
        TURN++;

        return is_draw;
    }

    DllExport int EvaluateBoard(int side) {
        int result = 0;
        if (CountLegalMoves(side) == 0) {
            if (IsSphereInCheck(side))
                result = CHECKMATE;
            else
                result = STALEMATE;
        }
        else if (CheckDrawnGame()) {
            result = DRAW_GAME;
        }

        return result;
    }

    DllExport void AbortGame() {
        ABORT_GAME = true;
    }

    //Sets the possible moves to BB_VALUE
    DllExport void SetPossibleMoves(int type, int side, int block) {
        if (type == T)
            BB_VALUE = GetPossibleTetraMoves(side, block);
        else if (type == D)
            BB_VALUE = GetPossibleDodecaMoves(block);
        else if (type == O)
            BB_VALUE = GetPossibleOctaMoves(block);
        else if (type == C)
            BB_VALUE = GetPossibleCubeMoves(block);
        else if (type == I)
            BB_VALUE = GetPossibleOctaMoves(block) | GetPossibleCubeMoves(block);
        else if (type == S)
            BB_VALUE = GetPossibleSphereMoves(block);
        else 
            BB_VALUE = GetPossibleTetraMoves(side, block);
    }

    // Sets the legal moves to BB_VALUE
    DllExport void SetLegalMoves(int type, int side, int block) {
        SetGlobalBitBoards();
        BB_VALUE = get_legal_moves(type, side, block);
    }

    //Used for grabbing the info in BB_VALUE
    //We can't return Int343, so we need a helper to access the individual 64bit long values.
    DllExport U64 GetBBValue(int index) {
        return GetBitsU64(BB_VALUE, index);
    }

    DllExport int32_t GetMoveAtTurn(int turn) {
        if (turn < 0 || turn >= TURN || turn >= MAX_TURNS) return 0;
        return TurnList[turn].move;
    }

    //Replays a saved move on the board, so each turn's repetition key matches the game
    DllExport void AddToTurnList(int32_t move) {
        U64 key = MakeTTKey(BuildTranspositionKey(get_move_side(move)), move);
        MakeRealMove({key, move});
    }

    DllExport int GetTurn() {
        return TURN;
    }

    DllExport int GetSide() {
        return SIDE;
    }
}

/*
* CHECK-LIST:
* Y Implement Transposition Table
* Y Implement Late Move Reduction
* Y Implement Null Move
* Y PVS Searching
* Y PV Node Check
* Y PV Move Ordering
* Y History Heuristic
* Y Killer Moves
* Y Razoring
* Y Futility Pruning
* Y Evaluation Pruning
* Y Lazy SMP / Multi-threading
* Y Mate Distance Pruning
* Y Mate Count Pruning
* Y Implement Quisesence + Delta Search
* N Probability Cut
* Y Isolated Pawn Evaluation
* Y Add Code to handle being in_check
* Y Static Exchange Evaluation
* Y SEE Pruning
* Y Iterative See Move Ordering
* N Add Mobility Scoring to Evaluation
* Y Add Check Scoring to Evaluation
* Y Implement Search Timeout
* Y  Implement multi-thread searching during player's turn
* Y Iterative Deepening
*/
int main(int argc, char **argv) {
    DIFFICULTY = HARD;

    if (argc >= 2 && string(argv[1]) == "bench") { RunBenchCommand(argc, argv); return 0; }
    if (argc >= 2 && string(argv[1]) == "benchgen") { GenerateBenchPositions(); return 0; }
    if (argc >= 2 && string(argv[1]) == "keytest") { RunKeyTest(); return 0; }
    if (argc >= 2 && string(argv[1]) == "move") { RunMoveCommand(argc, argv); return 0; }

    bool play_auto = true;
    bool restricted_testing = false;
    bool run_tests = false;

    if (restricted_testing) {
        THREAD_COUNT = 1;
        DEPTH = 8;
        TIME_LIMIT = 60000000; //30 Seconds
    }

    if (run_tests) {
        TestSetGetPop();
        TestOperators();
        TestLeftRightShifts();
        TestBitScanMethods();
        TestForwardScanPop();
        TestGetFirstBit();
    }
    else if (play_auto)
    {
       SelfPlay();
    }  

    return 0;
}
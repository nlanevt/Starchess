#!/usr/bin/env python3
"""Engine match: plays engine A against engine B from fixed openings, each opening with both colors.

    python3 tools/match.py <engineA> <engineB> [--ms 1000] [--threads 4] [--parallel 2]
                           [--openings bench/openings.txt] [--maxply 400]

Each move runs the engine's `move` command in a new process, with the game so far in a history file
so the engine can avoid repetitions. Repetition (same position 3 times), stalemate and the ply limit
are draws, except that at the ply limit a material lead of at least 1000 (an Icosa) wins.
"""
import argparse, math, os, subprocess, tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor

CHECKMATE, STALEMATE, DRAW_GAME = 100, 101, 102
PIECE_VALUES = {'t': 100, 'd': 320, 'o': 325, 'c': 500, 'i': 1000}
ADJUDICATE_MARGIN = 1000


def material(board):
    """White material minus Black material (uppercase = White)."""
    return sum(PIECE_VALUES.get(c.lower(), 0) * (1 if c.isupper() else -1) for c in board)


def read_openings(path):
    openings = []
    for line in open(path):
        line = line.strip()
        if line and not line.startswith('#') and '|' in line:
            name, fen = line.split('|', 1)
            openings.append((name, fen))
    return openings


def play(engine_white, engine_black, fen, args):
    """Returns (result for white: 1, 0.5, 0, reason, plies)."""
    seen = Counter()
    history = tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False)
    history.close()
    try:
        return play_moves(engine_white, engine_black, fen, args, seen, history.name)
    finally:
        os.unlink(history.name)


def play_moves(engine_white, engine_black, fen, args, seen, history_path):
    for ply in range(args.maxply):
        board, side = fen.split()
        seen[fen] += 1
        if seen[fen] >= 3:
            return 0.5, 'repetition', ply
        engine = engine_white if side == 'w' else engine_black
        out = subprocess.run([engine, 'move', str(args.ms), str(args.threads), board, side, history_path],
                             capture_output=True, text=True, stdin=subprocess.DEVNULL).stdout
        line = [l for l in out.splitlines() if l.startswith('RESULT')][-1].split()
        flag, new_fen = int(line[1]), line[4] + ' ' + line[5]
        if flag == CHECKMATE:
            return (0.0 if side == 'w' else 1.0), 'checkmate', ply
        if flag in (STALEMATE, DRAW_GAME):
            return 0.5, 'stalemate' if flag == STALEMATE else 'draw', ply
        fen = new_fen
        with open(history_path, 'a') as history:
            history.write(fen + '\n')
    balance = material(fen.split()[0])
    if balance >= ADJUDICATE_MARGIN:
        return 1.0, f'ply limit, material {balance:+d}', args.maxply
    if balance <= -ADJUDICATE_MARGIN:
        return 0.0, f'ply limit, material {balance:+d}', args.maxply
    return 0.5, f'ply limit, material {balance:+d}', args.maxply


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('engine_a')
    parser.add_argument('engine_b')
    parser.add_argument('--ms', type=int, default=1000)
    parser.add_argument('--threads', type=int, default=4)
    parser.add_argument('--parallel', type=int, default=2)
    parser.add_argument('--openings', default='bench/openings.txt')
    parser.add_argument('--maxply', type=int, default=400)
    args = parser.parse_args()

    games = []
    for name, fen in read_openings(args.openings):
        games.append((name, 'A', fen))  # A plays White
        games.append((name, 'B', fen))

    def run(game):
        name, a_white, fen = game
        white, black = (args.engine_a, args.engine_b) if a_white == 'A' else (args.engine_b, args.engine_a)
        result, reason, plies = play(white, black, fen, args)
        a_score = result if a_white == 'A' else 1 - result
        print(f'{name:18s} A={"White" if a_white == "A" else "Black"}  A scores {a_score:.1f}  ({reason}, {plies} plies)', flush=True)
        return a_score

    with ThreadPoolExecutor(args.parallel) as pool:
        scores = list(pool.map(run, games))

    wins, draws, losses = scores.count(1.0), scores.count(0.5), scores.count(0.0)
    total = sum(scores) / len(scores)
    elo = -400 * math.log10(1 / total - 1) if 0 < total < 1 else float('inf') * (1 if total else -1)
    print(f'\nA vs B: +{wins} ={draws} -{losses}  score {total * 100:.0f}%  (about {elo:+.0f} Elo, {len(scores)} games)')


if __name__ == '__main__':
    main()

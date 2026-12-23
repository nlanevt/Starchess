# Starchess
3-D Chess Game

 ♜ ♞ ♝ ♞ ♜  <br/>
 ♞ ♛ ♝ ♛ ♞  <br/>
 ♝ ♝ ♚ ♝ ♝  <br/>
 ♞ ♛ ♝ ♛ ♞  <br/>
 ♜ ♞ ♝ ♞ ♜  <br/>

# Draw Rules
A game is won by checkmating the opposing Sphere. A game is drawn when any of the following happens:

1. **Stalemate** – the player to move is not in check but has no legal move.
2. **Repetition** – the same position, with the same player to move, occurs for the third time.
3. **150-ply rule** – 150 plies (75 moves by each player) pass without a capture or a Tetra move.
4. **Dead position** – checkmate has become impossible for both players. This happens only when every piece left besides the two Spheres is an Octa on an odd square, or no other pieces remain. Any number of such Octas, on either side, can never give checkmate.
5. **Turn limit** – the game reaches 1,000 plies (500 moves by each player).

# Commands:
./starchess - runs the program.<br/>
continuous - makes the engine play itself.<br/>
log20 - logs the next 20 turns<br/>
logrun n - logs to the end of the game, showing the board every n turns (default 10)<br/>

# Plugins:
tools/build_plugins.sh [ios|mac|android] - builds the engine plugins and copies them into the Unity project (no argument = all three).<br/>
Difficulty: the app calls SetDifficulty(0 Easy, 1 Normal, 2 Hard). Easy searches 2 plies with a random pick among close moves, Normal 4 plies, Hard has no depth limit.<br/>

# Note:
At the moment, only self-play is available. Playing against the engine is currently not possible.<br/>

# Starchess
3-D Chess Game

 ♜ ♞ ♝ ♞ ♜  <br/>
 ♞ ♛ ♝ ♛ ♞  <br/>
 ♝ ♝ ♚ ♝ ♝  <br/>
 ♞ ♛ ♝ ♛ ♞  <br/>
 ♜ ♞ ♝ ♞ ♜  <br/>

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

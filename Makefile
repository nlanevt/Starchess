starchess:
	g++ -std=c++11 -g -o bin/starchess src/*.cpp
run:
	./bin/starchess

# Optimized build (closer to the Unity/Xcode release builds); use this for all performance measurements
release:
	g++ -std=c++11 -O2 -o bin/starchess-release src/*.cpp

# Runs the default benchmark suite on bench/positions.txt
bench: release
	./bin/starchess-release bench

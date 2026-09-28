# Part A — Link Scheduling. Builds the server and client.
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pthread
LDFLAGS  ?= -pthread

HEADERS = json.hpp config.hpp net.hpp

.PHONY: all clean
all: server client

server: server.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ server.cpp $(LDFLAGS)

client: client.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ client.cpp $(LDFLAGS)

clean:
	rm -f server client

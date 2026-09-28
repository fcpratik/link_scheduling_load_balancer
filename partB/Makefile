# Part B — Load Balancer. Builds the LB plus the Part A server/client that the
# backends and the load driver reuse (copied here so Part B is self-contained).
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pthread
LDFLAGS  ?= -pthread

HEADERS = json.hpp config.hpp net.hpp

.PHONY: all clean
all: lb server client

lb: lb.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ lb.cpp $(LDFLAGS)

server: server.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ server.cpp $(LDFLAGS)

client: client.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) -o $@ client.cpp $(LDFLAGS)

clean:
	rm -f lb server client

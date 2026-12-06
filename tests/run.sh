#!/bin/sh
# Builds and runs all tests (needs only g++). Run from the project root: sh tests/run.sh
set -e
for t in util engine corpus; do
  g++ -std=c++17 -Wall -Wextra -O1 -fsanitize=address,undefined -Itests tests/${t}_test.cpp -o /tmp/ai_deco_${t}_test
  /tmp/ai_deco_${t}_test | tail -${TAIL:-1}
done

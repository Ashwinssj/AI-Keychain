cmake_minimum_required(VERSION 3.16)

# Build only what the firmware needs: main and what it requires.
set(COMPONENTS main)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ai_keychain)

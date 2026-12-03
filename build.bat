@echo off
g++ -std=c++17 -pthread -Wall -Wextra main.cpp process.cpp memory.cpp scheduler.cpp -o csopesy.exe
if %ERRORLEVEL% neq 0 exit /b %ERRORLEVEL%

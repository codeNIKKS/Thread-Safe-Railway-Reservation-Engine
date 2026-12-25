@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\Tools\VsDevCmd.bat"
cl.exe /EHsc /std:c++14 main.cpp /Fe:main.exe

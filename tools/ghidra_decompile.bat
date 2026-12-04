@echo off
rem Re-run the Ghidra reading pass: seed disasm32's starts, decompile all.
rem Needs work/func_starts.txt (tools/catalog.py) and an analysed project in
rem analysis/ghidra_proj (first run: add -import instead of -process).
set GHIDRA=%GHIDRA_HOME%
if "%GHIDRA%"=="" set GHIDRA=E:\_ROF\tools\ghidra_12.2_PUBLIC
for %%I in ("%~dp0..") do set ROOT=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\analysis\ghidra_proj" SegaRally -process RALLYD3D.EXE -scriptPath "%ROOT%\tools\ghidra" -postScript SeedAndDecompile.java "%ROOT%\work\func_starts.txt" "%ROOT%\analysis\out\rally_decomp.c"

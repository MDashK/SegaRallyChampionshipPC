@echo off
rem Compiles gl.hlsl to Xenos microcode headers with the XDK's fxc.exe.
rem Re-run after editing gl.hlsl; the generated headers are kept next to it.
setlocal
set XDK=%RXDK360%
if "%XDK%"=="" set XDK=E:\RXDK-360
set HERE=%~dp0
"%XDK%\bin\win32\fxc.exe" /nologo /T vs_3_0 /E mainVS /Vn g_glVS /Fh "%HERE%gl_vs.h" "%HERE%gl.hlsl" || exit /b 1
"%XDK%\bin\win32\fxc.exe" /nologo /T ps_3_0 /E psColor /Vn g_glColorPS /Fh "%HERE%gl_color_ps.h" "%HERE%gl.hlsl" || exit /b 1
"%XDK%\bin\win32\fxc.exe" /nologo /T ps_3_0 /E psModulate /Vn g_glModulatePS /Fh "%HERE%gl_modulate_ps.h" "%HERE%gl.hlsl" || exit /b 1
"%XDK%\bin\win32\fxc.exe" /nologo /T ps_3_0 /E psReplace /Vn g_glReplacePS /Fh "%HERE%gl_replace_ps.h" "%HERE%gl.hlsl" || exit /b 1
"%XDK%\bin\win32\fxc.exe" /nologo /T ps_3_0 /E psDecal /Vn g_glDecalPS /Fh "%HERE%gl_decal_ps.h" "%HERE%gl.hlsl" || exit /b 1
"%XDK%\bin\win32\fxc.exe" /nologo /T ps_3_0 /E psModTexAlpha /Vn g_glModTexAlphaPS /Fh "%HERE%gl_modtexalpha_ps.h" "%HERE%gl.hlsl" || exit /b 1
echo Shaders compiled

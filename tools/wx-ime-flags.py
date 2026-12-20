import subprocess, shlex, os, sys
args=shlex.split(subprocess.check_output(['wx-config','--libs','std','stc'], text=True))
for x in args:
    # In CMake's monolithic build glcanvas is part of wxmono; the GL
    # framework is supplied by Meson. No run path is needed for static wx.
    if x.startswith('-Wl,-rpath,') or x.endswith('OpenGL.framework'):
        continue
    if x.endswith('/libwx_osx_cocoau-3.4.a'):
        x='-lwx_osx_cocoau-3.4'
    print(x)

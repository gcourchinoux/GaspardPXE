CXX = cl
CXXFLAGS = /nologo /std:c++20 /EHsc /W4 /O2 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00
LIBS = user32.lib gdi32.lib comdlg32.lib iphlpapi.lib ws2_32.lib ole32.lib uuid.lib shell32.lib

!IFNDEF HHC
HHC = $(SYSTEMDRIVE)\Program Files (x86)\HTML Help Workshop\hhc.exe
!ENDIF

!IF EXIST("$(HHC)")
all: GaspardPXE.exe GaspardPXE.chm
!ELSE
all: GaspardPXE.exe
!ENDIF

help: GaspardPXE.chm

GaspardPXE.chm: help\GaspardPXE.hhp help\contents.hhc help\guide.html help\build.ps1
	powershell -NoProfile -ExecutionPolicy Bypass -File help\build.ps1 -Compiler "$(HHC)"

GaspardPXE.exe: main.obj pxe.obj windows-media.obj ipxe\winpe-client.exe
	link /nologo /subsystem:windows /out:$@ main.obj pxe.obj windows-media.obj $(LIBS)

ipxe\winpe-client.exe: winpe-client.cpp
	if not exist ipxe mkdir ipxe
	$(CXX) $(CXXFLAGS) /MT /Fe$@ winpe-client.cpp winhttp.lib

windows-media.obj: windows-media.cpp pxe.h
	$(CXX) $(CXXFLAGS) /c windows-media.cpp

main.obj: main.cpp pxe.h
	$(CXX) $(CXXFLAGS) /c main.cpp

pxe.obj: pxe.cpp pxe.h
	$(CXX) $(CXXFLAGS) /c pxe.cpp

ipxe:
	powershell -NoProfile -ExecutionPolicy Bypass -File download-ipxe.ps1

reactos:
	powershell -NoProfile -ExecutionPolicy Bypass -File download-reactos-loader.ps1

dist: GaspardPXE.exe
	powershell -NoProfile -ExecutionPolicy Bypass -File download-ipxe.ps1
	powershell -NoProfile -ExecutionPolicy Bypass -File download-reactos-loader.ps1
	powershell -NoProfile -ExecutionPolicy Bypass -File package-release.ps1

format:
	clang-format -i main.cpp pxe.cpp pxe.h windows-media.cpp winpe-client.cpp

clean:
	-if exist windows-media.obj del windows-media.obj
	-if exist winpe-client.obj del winpe-client.obj
	-if exist ipxe\winpe-client.exe del ipxe\winpe-client.exe
	-if exist main.obj del main.obj
	-if exist pxe.obj del pxe.obj
	-if exist GaspardPXE.exe del GaspardPXE.exe
	-if exist GaspardPXE.zip del GaspardPXE.zip
	-if exist GaspardPXE.chm del GaspardPXE.chm

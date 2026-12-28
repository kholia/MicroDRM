TEMPLATE = app
CONFIG += swarn_on sdk_no_version_check
TARGET = dream
OBJECTS_DIR = obj
DEFINES += EXECUTABLE_NAME=$$TARGET
LIBS += -L$$PWD/lib
INCLUDEPATH += $$PWD/include

# `portable_float` is the MCU-oriented numerical profile; keeping it separate
# lets the host use double precision as a regression reference.
portable_float {
    CONFIG += portable
    # Qualification builds must perform each source-level multiply and add
    # with an IEEE float rounding point. ARM64 and RISC-V otherwise contract
    # different resampler expressions into FMAs and produce different PCM LSBs.
    QMAKE_CFLAGS += -ffp-contract=off
    QMAKE_CXXFLAGS += -ffp-contract=off
}

# Dependency-minimal receive-only pilot. This deliberately disables qmake's
# host-library auto-detection and uses the in-tree KISS FFT backend. `sound`
# selects Dream's null/file interfaces; it does not pull a platform audio API.
portable {
    CONFIG += console sound libxaac
    CONFIG -= qtconsole fdk-aac opus sndfile speexdsp gps hamlib qwt \
              pulseaudio portaudio alsa soapysdr app_bundle
    DEFINES += DREAM_PORTABLE DREAM_PORTABLE_FFT
    # Journaline's NML decoder uses raw DEFLATE even in the headless build.
    LIBS += -lz
    portable_float {
        DEFINES += DREAM_REAL_FLOAT kiss_fft_scalar=float
        message("portable float profile: 32-bit DRM DSP samples")
    } else {
        DEFINES += kiss_fft_scalar=double
    }
    SOURCES += src/portable/kissfft/kiss_fft.c
    HEADERS += src/portable/kissfft/kiss_fft.h \
               src/portable/kissfft/_kiss_fft_guts.h
    QMAKE_CFLAGS_RELEASE += -Os -ffunction-sections -fdata-sections
    QMAKE_CXXFLAGS_RELEASE += -Os -ffunction-sections -fdata-sections \
                              -fvisibility=hidden
    macx:QMAKE_LFLAGS += -Wl,-dead_strip
    linux-*:QMAKE_LFLAGS += -Wl,--gc-sections
    message("portable profile: in-tree FFT and no optional host libraries")
}

# Fixed-point Fraunhofer decoder experiment. Apply this after the portable
# profile so it replaces libxaac instead of registering a second xHE decoder.
fdk_xhe {
    CONFIG -= libxaac
    CONFIG += fdk-aac
    message("portable xHE-AAC decoder: fixed-point FDK")
}

# Host integration harness for the experimental FFmpeg xHE-AAC decoder.  The
# caller supplies an already-configured minimal static FFmpeg build; this never
# changes the dependency boundary of the default portable/MCU profiles.
ffmpeg_aac {
    CONFIG -= libxaac fdk-aac
    isEmpty(FFMPEG_SOURCE_DIR) {
        FFMPEG_SOURCE_DIR = $$absolute_path(../../ffmpeg, $$PWD)
    }
    isEmpty(FFMPEG_BUILD_DIR) {
        error("CONFIG+=ffmpeg_aac requires FFMPEG_BUILD_DIR")
    }
    !exists($$FFMPEG_BUILD_DIR/libavcodec/libavcodec.a) {
        error("minimal FFmpeg libavcodec.a missing from FFMPEG_BUILD_DIR")
    }
    DEFINES += HAVE_FFMPEG_AAC
    # Generated public headers (avconfig.h/config_components.h) live in the
    # build tree and must precede the source tree.
    INCLUDEPATH += $$FFMPEG_BUILD_DIR $$FFMPEG_SOURCE_DIR
    LIBS += $$FFMPEG_BUILD_DIR/libavcodec/libavcodec.a \
            $$FFMPEG_BUILD_DIR/libavutil/libavutil.a \
            -framework CoreFoundation -framework CoreVideo \
            -framework CoreMedia -lpthread -lm
    PRE_TARGETDEPS += $$FFMPEG_BUILD_DIR/libavcodec/libavcodec.a \
                      $$FFMPEG_BUILD_DIR/libavutil/libavutil.a
    HEADERS += src/sourcedecoders/ffmpeg_aac_codec.h
    SOURCES += src/sourcedecoders/ffmpeg_aac_codec.cpp
    message("with experimental FFmpeg DRM xHE-AAC decoder")
}

# Keep the MCU-oriented portable build dependency-minimal by default, while
# allowing the live host oracle to add only PortAudio for decoded PCM output.
# This must follow the portable block because that block intentionally removes
# every desktop audio backend.
host_audio {
    CONFIG += portaudio sound link_pkgconfig
    LIBS += -lz
    message("portable host oracle with PortAudio output")
}

# Standalone host half of the ESP32-S3 split receiver. The only shared-pipeline
# change is a compile-time-gated tap immediately after OFDM demodulation.
split_ofdm_host {
    DEFINES += DREAM_SPLIT_OFDM_HOST
    INCLUDEPATH += $$PWD/src \
                   $$absolute_path(../mcu-pilot/split-ofdm-s3/host, $$PWD) \
                   $$absolute_path(../mcu-pilot/split-ofdm-s3/protocol, $$PWD)
    HEADERS += $$absolute_path(../mcu-pilot/split-ofdm-s3/host/ofdm_sender.h, $$PWD) \
               $$absolute_path(../mcu-pilot/split-ofdm-s3/protocol/ofdm_wire.h, $$PWD)
    SOURCES += $$absolute_path(../mcu-pilot/split-ofdm-s3/host/ofdm_sender.cpp, $$PWD)
    message("with runtime-selectable TCP Q15 OFDM/F32 equalized-cell sender")
}

# Host oracle for the MCU Mode-A OFDM kernel. The fixed core remains a small,
# separately testable C library and is only linked when explicitly selected.
fixed_ofdm {
    isEmpty(DREAM_FIXED_CORE_DIR) {
        DREAM_FIXED_CORE_DIR = $$absolute_path(../mcu-pilot/build/host-fixed, $$PWD)
    }
    DEFINES += DREAM_FIXED_OFDM
    INCLUDEPATH += $$absolute_path(../mcu-pilot/components/dream_fixed/include, $$PWD)
    LIBS += $$DREAM_FIXED_CORE_DIR/libdream_fixed_core.a -lm
    PRE_TARGETDEPS += $$DREAM_FIXED_CORE_DIR/libdream_fixed_core.a
    message("with Q15 9x128 Mode-A OFDM FFT")
}
fixed_timesync {
    DEFINES += DREAM_FIXED_TIMESYNC
    message("with Q15 ESP-DSP time-sync FIR")
}
contains(QT_VERSION, ^4\\..*) {
    VERSION_MESSAGE = Qt 4
}
contains(QT_VERSION, ^5\\..*) {
    VERSION_MESSAGE = Qt 5
    MMPATH = /usr/include/qt5/QtMultimedia/qaudioinput.h
}
contains(QT_VERSION, ^6\\..*) {
    VERSION_MESSAGE = Qt 6
    QT += core5compat
    MMPATH = /usr/include/qt6/QtMultimedia/qaudioinput.h
}
unix:!cross_compile {
    message (QMAKE_HOST is $$QMAKE_HOST.arch)
    equals(QMAKE_HOST.arch, arm64) {
        PREFIX = /opt/homebrew
    } else {
        PREFIX = /usr/local
    }
}
CONFIG(debug, debug|release) {
    DEBUG_MESSAGE = debug
}
else {
    DEBUG_MESSAGE = release
}
console {
    QT -= core gui core5compat
    # A console executable inside a .app bundle has surprising terminal and
    # working-directory semantics on macOS.  Emit an ordinary CLI binary.
    macx:CONFIG -= app_bundle
    UI_MESSAGE = console mode
    VERSION_MESSAGE = No Qt
    qualification_runner {
        DEFINES += DREAM_EMBEDDED_IO DREAM_ESP32 DREAM_ESP32_HOST
        INCLUDEPATH += $$PWD/src \
                       $$absolute_path(../mcu-pilot/components/dream_rx/include, $$PWD) \
                       $$absolute_path(../mcu-pilot/split-ofdm-s3/protocol, $$PWD)
        SOURCES += $$absolute_path(../mcu-pilot/components/dream_rx/dream_esp32.cpp, $$PWD) \
                   $$absolute_path(../mcu-pilot/tools/qualification_runner.cpp, $$PWD)
        message("finite embedded-I/O qualification runner")
    } else {
        SOURCES += src/main.cpp
	unix:!cross_compile {
		DEFINES += USE_CONSOLEIO
		HEADERS += src/linux/ConsoleIO.h
		SOURCES += src/linux/ConsoleIO.cpp
		LIBS += -lpthread
		message("with terminal user interface")
	}
    }
}
qtconsole {
    QT -= gui
    QT += xml network
    UI_MESSAGE = console mode
    SOURCES += src/main-Qt/main.cpp
	unix:!cross_compile {
		HEADERS += src/linux/ConsoleIO.h
		SOURCES += src/linux/ConsoleIO.cpp
		message("with terminal user interface")
	}
}
contains(QT,gui) {
    UI_MESSAGE = GUI mode
    RESOURCES = src/GUI-QT/res/icons.qrc
    QT += network xml widgets
    INCLUDEPATH += src/GUI-QT
    VPATH += src/GUI-QT
    win32 {
        RC_FILE = windows/dream.rc
        RC_INCLUDEPATH = $$PWD/src/GUI-QT/res
    }
    macx:RC_FILE = src/GUI-QT/res/macicons.icns
    CONFIG += qwt
    UI_DIR = ui
    MOC_DIR = moc
    contains(QT,webenginewidgets) {
        FORMS += BWSViewer.ui
        HEADERS += src/GUI-QT/BWSViewer.h
        SOURCES += src/GUI-QT/BWSViewer.cpp
        message('with BWS')
    }
    FORMS += \
        AboutDlgbase.ui \
        AMMainWindow.ui \
        AMSSDlgbase.ui \
        AACCodecParams.ui \
        OpusCodecParams.ui \
        DRMMainWindow.ui \
        EPGDlgbase.ui \
        FMMainWindow.ui \
        GeneralSettingsDlgbase.ui \
        JLViewer.ui \
        LiveScheduleWindow.ui \
        MultSettingsDlgbase.ui \
        SlideShowViewer.ui \
        StationsDlgbase.ui \
        systemevalDlgbase.ui \
        TransmDlgbase.ui
    HEADERS += \
        src/GUI-QT/AnalogDemDlg.h \
        src/GUI-QT/CWindow.h \
        src/GUI-QT/DialogUtil.h \
        src/GUI-QT/DRMPlot.h \
        src/GUI-QT/EPGDlg.h \
        src/GUI-QT/EvaluationDlg.h \
        src/GUI-QT/fdrmdialog.h \
        src/GUI-QT/fmdialog.h \
        src/GUI-QT/GeneralSettingsDlg.h \
        src/GUI-QT/jlbrowser.h \
        src/GUI-QT/JLViewer.h \
        src/GUI-QT/LiveScheduleDlg.h \
        src/GUI-QT/MultColorLED.h \
        src/GUI-QT/MultSettingsDlg.h \
        src/GUI-QT/Schedule.h \
        src/GUI-QT/SlideShowViewer.h \
        src/GUI-QT/SoundCardSelMenu.h \
        src/GUI-QT/StationsDlg.h \
        src/GUI-QT/OpusCodecParams.h \
        src/GUI-QT/AACCodecParams.h \
        src/GUI-QT/TransmDlg.h
    SOURCES += \
        src/GUI-QT/AnalogDemDlg.cpp \
        src/GUI-QT/CWindow.cpp \
        src/GUI-QT/DialogUtil.cpp \
        src/GUI-QT/DRMPlot.cpp \
        src/GUI-QT/EPGDlg.cpp \
        src/GUI-QT/EvaluationDlg.cpp \
        src/GUI-QT/fdrmdialog.cpp \
        src/GUI-QT/fmdialog.cpp \
        src/GUI-QT/GeneralSettingsDlg.cpp \
        src/GUI-QT/jlbrowser.cpp \
        src/GUI-QT/JLViewer.cpp \
        src/GUI-QT/LiveScheduleDlg.cpp \
        src/GUI-QT/MultColorLED.cpp \
        src/GUI-QT/MultSettingsDlg.cpp \
        src/GUI-QT/Schedule.cpp \
        src/GUI-QT/SlideShowViewer.cpp \
        src/GUI-QT/SoundCardSelMenu.cpp \
        src/GUI-QT/StationsDlg.cpp \
        src/GUI-QT/OpusCodecParams.cpp \
        src/GUI-QT/AACCodecParams.cpp \
        src/GUI-QT/TransmDlg.cpp \
        src/GUI-QT/main.cpp
}
message($$VERSION_MESSAGE $$DEBUG_MESSAGE $$UI_MESSAGE)
unix {
  cross_compile {
    UNAME = $$system(uname -s)
    message(building on $$UNAME)
    message(building for $$QMAKESPEC)
  }
  else {
    UNAME = $$system(uname -s)
    message(building on $$UNAME for this platform)
  }
}
macx {
    QMAKE_MACOSX_DEPLOYMENT_TARGET = 15.0
    VERSION="2.3.1 (mjf)"
    BUILD_NUMBER="(231)"
    LONG_VERSION="$$VERSION"
    !portable {
    plist.input = $$PWD/macx/Info.plist.in
    plist.output = $$PWD/macx/Info.plist
    QMAKE_SUBSTITUTES += plist
    QMAKE_INFO_PLIST = $$PWD/macx/Info.plist
    contains(QT, core) {
#        QT += webenginewidgets
        !sound {
            QT += multimedia
            CONFIG += sound
        }
    }
    QT_CONFIG -= no-pkg-config
    PKG_CONFIG = $$PREFIX/bin/pkg-config
    INCLUDEPATH += $$PREFIX/include
    LIBS += -L$$PREFIX/lib

    # A non-Qt macOS console build needs an actual CoreAudio client. Passing
    # CONFIG+=sound used to suppress generic auto-detection while adding no
    # implementation, leaving CSoundInNull as the only backend.
    console:!portable {
        packagesExist(portaudio-2.0) {
            CONFIG += portaudio sound
        } else {
            error("macOS console mode requires PortAudio (brew install portaudio)")
        }
    }

    QMAKE_LFLAGS += -F$$PREFIX/lib
    LIBS += -framework CoreFoundation -framework CoreServices -lpcap
    LIBS += -framework CoreAudio -framework AudioToolbox -framework AudioUnit
    DEFINES += HAVE_LIBPCAP
    packagesExist(sndfile) {
        CONFIG += sndfile
    }
    packagesExist(hamlib) {
        CONFIG += hamlib
    }
    packagesExist(speex) {
        CONFIG += speexdsp
    }
    #packagesExist(libgps) {
    exists(/usr/include/gps.h) | \
    exists($$PREFIX/include/gps.h) {
        CONFIG += gps
    }
    packagesExist(fdk-aac) {
        CONFIG += fdk-aac
    }
    }
}
linux-* {
  LIBS += -ldl -lrt
}
android {
    CONFIG += sound fdk-aac
    SOURCES += src/android/platform_util.cpp src/android/soundin.cpp src/android/soundout.cpp
    HEADERS += src/android/platform_util.h src/android/soundin.h src/android/soundout.h
    QT -= webkitwidgets
    QT += svg multimedia
}
unix {
    target.path = /usr/bin
    documentation.path = /usr/share/man/man1
    documentation.files = linux/dream.1
    INSTALLS += documentation
    INSTALLS += target
    SOURCES += src/linux/Pacer.cpp
    !portable {
        CONFIG += link_pkgconfig
        LIBS += -lfftw3 -lz
    }
    DEFINES += HAVE_DLFCN_H \
           HAVE_MEMORY_H \
           HAVE_STDINT_H \
           HAVE_STDLIB_H
    DEFINES += HAVE_STRINGS_H \
           HAVE_STRING_H \
           STDC_HEADERS
    DEFINES += HAVE_INTTYPES_H \
           HAVE_STDINT_H \
           HAVE_SYS_STAT_H \
           HAVE_SYS_TYPES_H \
           HAVE_UNISTD_H
    !portable:DEFINES += HAVE_LIBZ
}
unix:!cross_compile {
    !portable {
    DEFINES += HAVE_LIBPCAP
    LIBS += -lpcap
    !sound {
        #check for multimedia before portaudio
        exists($$MMPATH) {
            QT += multimedia
            CONFIG += sound
        } else {
            # check for pulseaudio before portaudio
            exists(/usr/include/pulse/pulseaudio.h) | \
            exists($$PREFIX/include/pulse/pulseaudio.h) {
            #packagesExist(libpulse)
            CONFIG += pulseaudio sound
            } else {
                exists(/usr/include/portaudio.h) | \
                exists($$PREFIX/include/portaudio.h) {
                #packagesExist(portaudio-2.0)
                CONFIG += portaudio sound
                }
            }
        }
    }
    qt5|contains(QT_VERSION, ^4\\.8.*) {
      packagesExist(sndfile) {
        CONFIG += sndfile
      }
      packagesExist(hamlib) {
        CONFIG += hamlib
      }
      packagesExist(libgps) {
        CONFIG += gps
      }
      packagesExist(opus) {
        CONFIG += opus
      }
      packagesExist(speexdsp) {
        CONFIG += speexdsp
      }
    }
    else {
      exists(/usr/include/sndfile.h) | \
      exists($$PREFIX/include/sndfile.h) {
        CONFIG += sndfile
      }
      exists(/usr/include/hamlib/rig.h) | \
      exists(/usr/local/include/hamlib/rig.h) | \
      exists($$PREFIX/include/hamlib/rig.h) {
          CONFIG += hamlib
      }
      exists(/usr/include/gps.h) | \
      exists($$PREFIX/include/gps.h) {
        CONFIG += gps
      }
      exists(/usr/include/opus/opus.h) | \
      exists($$PREFIX/include/opus/opus.h) {
       CONFIG += opus
      }
      exists(/usr/include/speex/speex_preprocess.h) | \
      exists($$PREFIX/include/speex/speex_preprocess.h) {
       CONFIG += speexdsp
      }
    }
    }
}
win32:cross_compile {
  message(win32 cross compile)
  CONFIG += mxe
  target.path = $$absolute_path(../..)/usr/$$replace(QMAKE_CC,-gcc,)/bin
  INSTALLS += target
  message($$target.path)
}
win32 {
  CONFIG += fdk-aac
  LIBS += -lwpcap -lpacket -lmincore
  DEFINES += HAVE_SETUPAPI HAVE_LIBZ _CRT_SECURE_NO_WARNINGS HAVE_LIBZ HAVE_LIBPCAP
  SOURCES += src/windows/Pacer.cpp src/windows/platform_util.cpp
  HEADERS += src/windows/platform_util.h
  LIBS += -lsetupapi
  contains(QT,multimedia) {
	CONFIG += sound
  }
  else {
    HEADERS += src/windows/Sound.h
    SOURCES += src/windows/Sound.cpp
    LIBS += -lwinmm
    message("with mmsystem")
	CONFIG += sound
  }
  win32-g++ {
	DEFINES += HAVE_STDINT_H
	LIBS += -lz -lfftw3
  }
  else {
	DEFINES += NOMINMAX
        QMAKE_LFLAGS_RELEASE += /NODEFAULTLIB:libcmtd.lib
	QMAKE_LFLAGS_DEBUG += /NODEFAULTLIB:libcmtd.lib
	QMAKE_LFLAGS_DEBUG += /NODEFAULTLIB:libcmt.lib
        LIBS += -lzlib1 -llibfftw3-3
  }
  mxe {
    message('MXE')
    !minimal:CONFIG += sndfile hamlib opus
    minimal {
        HEADERS += src/windows/Sound.h
        SOURCES += src/windows/Sound.cpp
        LIBS += -lwinmm
    }
    CONFIG += speexdsp sound
    #!console:QT += multimedia
  }
  else {
    exists($$PWD/include/speex/speex_preprocess.h) {
      CONFIG += speexdsp
    }
    exists($$PWD/include/hamlib/rig.h) {
      CONFIG += hamlib
    }
    exists($$PWD/include/sndfile.h) {
        CONFIG += sndfile
    }
    exists($$PWD/include/opus/opus.h) {
        CONFIG += opus
    }

  }
}

# A repository checkout keeps the pinned FDK-AAC source next to Dream.  Use it
# directly when no system package was detected, and build the static library in
# Dream's output directory so the source checkout itself remains untouched.
!ffmpeg_aac:!fdk-aac:exists($$PWD/../fdk-aac/CMakeLists.txt) {
    CONFIG += fdk-aac
}
fdk-aac {
     DEFINES += HAVE_LIBFDK_AAC HAVE_USAC
     !isEmpty(FDK_AAC_PREFIX) {
         INCLUDEPATH += $$FDK_AAC_PREFIX/include
         LIBS += -L$$FDK_AAC_PREFIX/lib
     }
     isEmpty(FDK_AAC_PREFIX):isEmpty(FDK_AAC_STATIC_LIB) {
         isEmpty(FDK_AAC_SOURCE_DIR) {
             FDK_AAC_SOURCE_DIR = $$absolute_path(../fdk-aac, $$PWD)
         }
         exists($$FDK_AAC_SOURCE_DIR/CMakeLists.txt) {
             FDK_AAC_BUILD_DIR = $$OUT_PWD/obj/fdk-aac
             FDK_AAC_STATIC_LIB = $$FDK_AAC_BUILD_DIR/libfdk-aac.a
             FDK_AAC_CMAKE_PLATFORM_ARGS =
             macx:FDK_AAC_CMAKE_PLATFORM_ARGS = \
                 -D CMAKE_OSX_DEPLOYMENT_TARGET=$$QMAKE_MACOSX_DEPLOYMENT_TARGET
             INCLUDEPATH += $$FDK_AAC_SOURCE_DIR/libAACdec/include \
                            $$FDK_AAC_SOURCE_DIR/libAACenc/include \
                            $$FDK_AAC_SOURCE_DIR/libSYS/include

             fdk_aac_build.target = $$FDK_AAC_STATIC_LIB
             fdk_aac_build.commands = cmake -S $$shell_quote($$FDK_AAC_SOURCE_DIR) \
                 -B $$shell_quote($$FDK_AAC_BUILD_DIR) \
                 -D CMAKE_BUILD_TYPE=Release \
                 -D BUILD_SHARED_LIBS=OFF \
                 -D BUILD_PROGRAMS=OFF \
                 -D FDK_AAC_INSTALL_CMAKE_CONFIG_MODULE=OFF \
                 -D FDK_AAC_INSTALL_PKGCONFIG_MODULE=OFF \
                 $$FDK_AAC_CMAKE_PLATFORM_ARGS \
                 && cmake --build $$shell_quote($$FDK_AAC_BUILD_DIR) \
                    --config Release --parallel
             QMAKE_EXTRA_TARGETS += fdk_aac_build
             message("with sibling fdk-aac source at $$FDK_AAC_SOURCE_DIR")
         }
     }
     unix:!macx {
         INCLUDEPATH += /usr/include/fdk-aac
         LIBS += -L/usr/lib64/fdk-aac
     }
     !isEmpty(FDK_AAC_STATIC_LIB) {
         LIBS += $$FDK_AAC_STATIC_LIB
         PRE_TARGETDEPS += $$FDK_AAC_STATIC_LIB
     } else {
         LIBS += -lfdk-aac
     }
     HEADERS += src/sourcedecoders/fdk_aac_codec.h
     SOURCES += src/sourcedecoders/fdk_aac_codec.cpp
     message("with fdk-aac")
}
libxaac {
     DEFINES += HAVE_LIBXAAC
     isEmpty(LIBXAAC_PORT_DIR) {
         LIBXAAC_PORT_DIR = $$absolute_path(../mcu-pilot/build/host, $$PWD)
     }
     isEmpty(LIBXAAC_PORT_INCLUDE) {
         LIBXAAC_PORT_INCLUDE = $$absolute_path(../mcu-pilot/components/libxaac_port/include, $$PWD)
     }
     !exists($$LIBXAAC_PORT_DIR/libxaac_port.a) {
         error("libxaac_port.a missing; build mcu-pilot first or set LIBXAAC_PORT_DIR")
     }
     INCLUDEPATH += $$LIBXAAC_PORT_INCLUDE
     LIBS += $$LIBXAAC_PORT_DIR/libxaac_port.a -lm
     PRE_TARGETDEPS += $$LIBXAAC_PORT_DIR/libxaac_port.a
     HEADERS += src/sourcedecoders/libxaac_codec.h
     SOURCES += src/sourcedecoders/libxaac_codec.cpp
     message("with low-memory libxaac xHE-AAC decoder")
}
opus {
    DEFINES += HAVE_LIBOPUS USE_OPUS_LIBRARY
    unix:LIBS += -lopus
    win32 {
        CONFIG(debug, debug|release) {
            LIBS += -lopusd
        }
        CONFIG(release, debug|release) {
            LIBS += -lopus
        }
    }
     message("with opus")
}
sndfile {
     DEFINES += HAVE_LIBSNDFILE
     unix:LIBS += -lsndfile
     win32:mxe:LIBS += -lsndfile -lvorbisenc -lvorbis -lFLAC -logg -lm
     win32:!mxe:LIBS += -lsndfile -lFLAC
     message("with libsndfile")
}
speexdsp {
     DEFINES += HAVE_SPEEX
     unix:LIBS += -lspeexdsp
     win32:!mxe:LIBS += -llibspeexdsp
     message("with libspeexdsp")
}
gps {
     DEFINES += HAVE_LIBGPS
     unix:LIBS += -lgps
     message("with gps")
}
hamlib {
     DEFINES += HAVE_LIBHAMLIB
     macx: {
        INCLUDEPATH += /usr/local/include
        LIBS += -L/usr/local/lib/
        LIBS += -framework IOKit
     }
     unix:LIBS += -lhamlib
     win32 {
       msvc* {
         LIBS += -llibhamlib-2
       }
       else {
         LIBS += -lhamlib -lusb-1.0
       }
     }
     HEADERS += src/util/Hamlib.h
     SOURCES += src/util/Hamlib.cpp
     contains(QT,core) {
       HEADERS += src/util-QT/Rig.h
       SOURCES += src/util-QT/Rig.cpp
     }
     contains(QT,gui) {
         HEADERS += src/GUI-QT/RigDlg.h
         SOURCES += src/GUI-QT/RigDlg.cpp
         FORMS += RigDlg.ui
     }
     message("with hamlib")
}
qwt {
    message("with Qwt")
    QT += svg concurrent
    macx {
#        INCLUDEPATH += /Library/Frameworks/qwt.framework/Headers
        INCLUDEPATH += $$PREFIX/opt/qwt-qt5/lib/qwt.framework/Headers
        QMAKE_LFLAGS += -F$$PREFIX/opt/qwt-qt5/lib
        LIBS += -framework qwt
    }
    win32 {
        INCLUDEPATH += $$PWD/include/qwt
        DEPENDPATH += $$PWD/include/qwt
        CONFIG(debug, debug|release) {
            LIBS += -lqwtd
        }
        CONFIG(release, debug|release) {
            LIBS += -lqwt
        }
    }
    unix!macx {
        # unix | win release
        LIBS += -lqwt-qt5
    }
    !crosscompile {
        exists(/usr/include/qwt/qwt.h) {
            INCLUDEPATH += /usr/include/qwt
        }
        exists(/usr/local/include/qwt/qwt.h) {
            INCLUDEPATH += /usr/local/include/qwt
        }
    }
}
alsa {
    DEFINES += USE_ALSA
    HEADERS += src/linux/alsain.h src/linux/alsaout.h src/linux/alsacommon.h
    SOURCES += src/linux/alsain.cpp src/linux/alsaout.cpp src/linux/alsacommon.cpp
    LIBS += -lasound
    message("with alsa")
}
portaudio {
    DEFINES += USE_PORTAUDIO
    HEADERS += src/sound/pa_ringbuffer.h \
    src/sound/drm_portaudio.h
    SOURCES += src/sound/drm_portaudio.cpp \
    src/sound/pa_ringbuffer.c
    LIBS += -lportaudio
    unix:PKGCONFIG += portaudio-2.0
    message("with portaudio")
}
pulseaudio {
    DEFINES += USE_PULSEAUDIO
    HEADERS += src/sound/drm_pulseaudio.h
    SOURCES += src/sound/drm_pulseaudio.cpp
    unix {
        macx {
#            INCLUDEPATH += /usr/local/Cellar/pulseaudio/12.2/include
            INCLUDEPATH += $$PREFIX/opt/pulseaudio/include
#            LIBS += -L/usr/local/Cellar/pulseaudio/12.2/lib -lpulse
            LIBS += -L$$PREFIX/opt/pulseaudio/lib -lpulse
        }
        else {
            PKGCONFIG += libpulse
        }
    }
    else {
        LIBS += -lpulse
    }
    message("with pulseaudio")
}
soapysdr {
    DEFINES += USE_SOAPYSDR
    LIBS += -lSoapySDR
    message("with SoapySDR")
}

HEADERS += \
    src/AMDemodulation.h \
    src/AMSSDemodulation.h \
    src/chanest/ChanEstTime.h \
    src/chanest/ChannelEstimation.h \
    src/chanest/IdealChannelEstimation.h \
    src/chanest/TimeLinear.h \
    src/chanest/TimeWiener.h \
    src/creceivedata.h \
    src/ctransmitdata.h \
    src/darkmode.h \
    src/datadecoding/DABMOT.h \
    src/datadecoding/DataDecoder.h \
    src/datadecoding/DataEncoder.h \
    src/datadecoding/epgutil.h \
    src/datadecoding/Experiment.h \
    src/datadecoding/journaline/cpplog.h \
    src/datadecoding/journaline/crc_8_16.h \
    src/datadecoding/journaline/dabdatagroupdecoder.h \
    src/datadecoding/journaline/dabdgdec_impl.h \
    src/datadecoding/Journaline.h \
    src/datadecoding/journaline/log.h \
    src/datadecoding/journaline/newsobject.h \
    src/datadecoding/journaline/newssvcdec.h \
    src/datadecoding/journaline/newssvcdec_impl.h \
    src/datadecoding/journaline/NML.h \
    src/datadecoding/journaline/Splitter.h \
    src/datadecoding/MOTSlideShow.h \
    src/DataIO.h \
    src/drmchannel/ChannelSimulation.h \
    src/DrmReceiver.h \
    src/DrmSimulation.h \
    src/DrmTransceiver.h \
    src/DrmTransmitter.h \
    src/FAC/FAC.h \
    src/GlobalDefinitions.h \
    src/InputResample.h \
    src/interleaver/BlockInterleaver.h \
    src/interleaver/SymbolInterleaver.h \
    src/IQInputFilter.h \
    src/matlib/Matlib.h \
    src/matlib/MatlibSigProToolbox.h \
    src/matlib/MatlibStdToolbox.h \
    src/MDI/AFPacketGenerator.h \
    src/MDI/MDIDecode.h \
    src/MDI/MDIDefinitions.h \
    src/MDI/MDIInBuffer.h \
    src/MDI/MDIRSCI.h \
    src/MDI/MDITagItemDecoders.h \
    src/MDI/MDITagItems.h \
    src/MDI/PacketInOut.h \
    src/MDI/PacketSinkFile.h \
    src/MDI/PacketSocket.h \
    src/MDI/PacketSourceFile.h \
    src/MDI/Pft.h \
    src/MDI/RCITagItems.h \
    src/MDI/RSCITagItemDecoders.h \
    src/MDI/RSISubscriber.h \
    src/MDI/TagItemDecoder.h \
    src/MDI/TagPacketDecoder.h \
    src/MDI/TagPacketDecoderMDI.h \
    src/MDI/TagPacketDecoderRSCIControl.h \
    src/MDI/TagPacketGenerator.h \
    src/mlc/BitInterleaver.h \
    src/mlc/ChannelCode.h \
    src/mlc/ConvEncoder.h \
    src/mlc/EnergyDispersal.h \
    src/mlc/Metric.h \
    src/mlc/MLC.h \
    src/mlc/QAMMapping.h \
    src/mlc/ViterbiDecoder.h \
    src/MSCMultiplexer.h \
    src/ofdmcellmapping/CellMappingTable.h \
    src/ofdmcellmapping/OFDMCellMapping.h \
    src/OFDM.h \
    src/Parameter.h \
    src/PlotManager.h \
    src/ReceptLog.h \
    src/resample/ResampleFilter.h \
    src/resample/Resample.h \
    src/Scheduler.h \
    src/SDC/SDC.h \
    src/SDC/audioparam.h \
    src/ServiceInformation.h \
    src/sound/audiofilein.h \
    src/sound/selectioninterface.h \
    src/sound/soundinterface.h \
    src/sound/soundnull.h \
    src/sourcedecoders/aac_codec.h \
    src/sourcedecoders/AudioCodec.h \
    src/sourcedecoders/AudioSourceDecoder.h \
    src/sourcedecoders/AudioSourceEncoder.h \
    src/sourcedecoders/null_codec.h \
    src/sourcedecoders/opus_codec.h \
    src/spectrumanalyser.h \
    src/sync/FreqSyncAcq.h \
    src/sync/SyncUsingPil.h \
    src/sync/TimeSyncFilter.h \
    src/sync/TimeSync.h \
    src/sync/TimeSyncTrack.h \
    src/tables/TableAMSS.h \
    src/tables/TableCarMap.h \
    src/tables/TableDRMGlobal.h \
    src/tables/TableFAC.h \
    src/tables/TableMLC.h \
    src/tables/TableQAMMapping.h \
    src/tables/TableStations.h \
    src/TextMessage.h \
    src/UpsampleFilter.h \
    src/util/AudioFile.h \
    src/util/Buffer.h \
    src/util/CRC.h \
    src/util/FileTyper.h \
    src/util/LibraryLoader.h \
    src/util/LogPrint.h \
    src/util/Modul.h \
    src/util/Pacer.h \
    src/util/Reassemble.h \
    src/util/Settings.h \
    src/util/Utilities.h \
    src/util/Vector.h \
    src/Version.h \
    src/MSC/logicalframe.h \
    src/MSC/audiosuperframe.h \
    src/MSC/aacsuperframe.h \
    src/MSC/xheaacsuperframe.h \
    src/MSC/frameborderdescription.h \
    src/resample/speexresampler.h \
    src/resample/cspectrumresample.h \
    src/resample/caudioresample.h \
    src/sourcedecoders/reverb.h \
    src/sourcedecoders/caudioreverb.h \
    src/sound/drm_soapySDR.h \
    src/tuner.h \
    src/sound/soundinterfacefactory.h \
    src/sound/SoundInInterfaceComposite.h
SOURCES += \
    src/AMDemodulation.cpp \
    src/AMSSDemodulation.cpp \
    src/chanest/ChanEstTime.cpp \
    src/chanest/ChannelEstimation.cpp \
    src/chanest/IdealChannelEstimation.cpp \
    src/chanest/TimeLinear.cpp \
    src/chanest/TimeWiener.cpp \
    src/creceivedata.cpp \
    src/ctransmitdata.cpp \
    src/darkmode.cpp \
    src/datadecoding/DABMOT.cpp \
    src/datadecoding/DataDecoder.cpp \
    src/datadecoding/DataEncoder.cpp \
    src/datadecoding/epgutil.cpp \
    src/datadecoding/Experiment.cpp \
    src/datadecoding/Journaline.cpp \
    src/datadecoding/journaline/crc_8_16.c \
    src/datadecoding/journaline/dabdgdec_impl.c \
    src/datadecoding/journaline/log.c \
    src/datadecoding/journaline/newsobject.cpp \
    src/datadecoding/journaline/newssvcdec_impl.cpp \
    src/datadecoding/journaline/NML.cpp \
    src/datadecoding/journaline/Splitter.cpp \
    src/datadecoding/MOTSlideShow.cpp \
    src/DataIO.cpp \
    src/drmchannel/ChannelSimulation.cpp \
    src/DrmReceiver.cpp \
    src/DrmSimulation.cpp \
    src/DrmTransmitter.cpp \
    src/FAC/FAC.cpp \
    src/InputResample.cpp \
    src/interleaver/BlockInterleaver.cpp \
    src/interleaver/SymbolInterleaver.cpp \
    src/IQInputFilter.cpp \
    src/matlib/MatlibSigProToolbox.cpp \
    src/matlib/MatlibStdToolbox.cpp \
    src/MDI/AFPacketGenerator.cpp \
    src/MDI/MDIDecode.cpp \
    src/MDI/MDIInBuffer.cpp \
    src/MDI/MDIRSCI.cpp \
    src/MDI/MDITagItemDecoders.cpp \
    src/MDI/MDITagItems.cpp \
    src/MDI/PacketSinkFile.cpp \
    src/MDI/PacketSocket.cpp \
    src/MDI/PacketSourceFile.cpp \
    src/MDI/Pft.cpp \
    src/MDI/RCITagItems.cpp \
    src/MDI/RSCITagItemDecoders.cpp \
    src/MDI/RSISubscriber.cpp \
    src/MDI/TagPacketDecoder.cpp \
    src/MDI/TagPacketDecoderMDI.cpp \
    src/MDI/TagPacketDecoderRSCIControl.cpp \
    src/MDI/TagPacketGenerator.cpp \
    src/mlc/BitInterleaver.cpp \
    src/mlc/ChannelCode.cpp \
    src/mlc/ConvEncoder.cpp \
    src/mlc/EnergyDispersal.cpp \
    src/mlc/Metric.cpp \
    src/mlc/MLC.cpp \
    src/mlc/QAMMapping.cpp \
    src/mlc/TrellisUpdateMMX.cpp \
    src/mlc/TrellisUpdateSSE2.cpp \
    src/mlc/ViterbiDecoder.cpp \
    src/MSCMultiplexer.cpp \
    src/ofdmcellmapping/CellMappingTable.cpp \
    src/ofdmcellmapping/OFDMCellMapping.cpp \
    src/OFDM.cpp \
    src/Parameter.cpp \
    src/PlotManager.cpp \
    src/ReceptLog.cpp \
    src/resample/Resample.cpp \
    src/resample/ResampleFilter.cpp \
    src/Scheduler.cpp \
    src/SDC/SDCReceive.cpp \
    src/SDC/SDCTransmit.cpp \
    src/SDC/audioparam.cpp \
    src/ServiceInformation.cpp \
    src/SimulationParameters.cpp \
    src/sound/audiofilein.cpp \
    src/sourcedecoders/aac_codec.cpp \
    src/sourcedecoders/AudioCodec.cpp \
    src/sourcedecoders/AudioSourceDecoder.cpp \
    src/sourcedecoders/AudioSourceEncoder.cpp \
    src/sourcedecoders/null_codec.cpp \
    src/sourcedecoders/opus_codec.cpp \
    src/spectrumanalyser.cpp \
    src/sync/FreqSyncAcq.cpp \
    src/sync/SyncUsingPil.cpp \
    src/sync/TimeSync.cpp \
    src/sync/TimeSyncFilter.cpp \
    src/sync/TimeSyncTrack.cpp \
    src/tables/TableCarMap.cpp \
    src/tables/TableFAC.cpp \
    src/tables/TableStations.cpp \
    src/TextMessage.cpp \
    src/util/CRC.cpp \
    src/util/FileTyper.cpp \
    src/util/LogPrint.cpp \
    src/util/Reassemble.cpp \
    src/util/Settings.cpp \
    src/util/Utilities.cpp \
    src/Version.cpp \
    src/sound/soundnull.cpp \
    src/DrmTransceiver.cpp \
    src/sound/soundinterface.cpp \
    src/sound/selectioninterface.cpp \
    src/MSC/logicalframe.cpp \
    src/MSC/audiosuperframe.cpp \
    src/MSC/aacsuperframe.cpp \
    src/MSC/xheaacsuperframe.cpp \
    src/MSC/frameborderdescription.cpp \
    src/resample/speexresampler.cpp \
    src/resample/cspectrumresample.cpp \
    src/resample/caudioresample.cpp \
    src/sourcedecoders/reverb.cpp \
    src/sourcedecoders/caudioreverb.cpp \
    src/sound/drm_soapySDR.cpp \
    src/tuner.cpp \
    src/sound/soundinterfacefactory.cpp \
    src/sound/SoundInInterfaceComposite.cpp

contains(QT,network) {
    HEADERS += src/MDI/PacketSocketHTTP.h
    SOURCES += src/MDI/PacketSocketHTTP.cpp
}

portable {
    # The pilot receives xHE-AAC only. Avoid compiling the dynamic AAC/Opus
    # loaders and their encoder paths into the portable executable.
    SOURCES -= src/sourcedecoders/aac_codec.cpp \
               src/sourcedecoders/opus_codec.cpp \
               src/ctransmitdata.cpp \
               src/drmchannel/ChannelSimulation.cpp \
               src/DrmSimulation.cpp \
               src/DrmTransmitter.cpp \
               src/SDC/SDCTransmit.cpp \
               src/SimulationParameters.cpp
    HEADERS -= src/sourcedecoders/aac_codec.h \
               src/sourcedecoders/opus_codec.h \
               src/ctransmitdata.h \
               src/drmchannel/ChannelSimulation.h \
               src/DrmSimulation.h \
               src/DrmTransmitter.h \
               src/SimulationParameters.h
}

contains(QT,core) {
    HEADERS += \
        src/GUI-QT/Logging.h \
        src/util-QT/epgdec.h \
        src/util-QT/EPG.h \
        src/util-QT/Util.h \
        src/main-Qt/ctrx.h \
        src/main-Qt/crx.h \
        src/main-Qt/ctx.h

    SOURCES += \
        src/GUI-QT/Logging.cpp \
        src/util-QT/EPG.cpp \
        src/util-QT/epgdec.cpp \
        src/util-QT/Util.cpp \
        src/main-Qt/ctrx.cpp \
        src/main-Qt/crx.cpp \
        src/main-Qt/ctx.cpp
}
!sound {
    error("no usable audio interface found - install pulseaudio or portaudio dev package")
}

OTHER_FILES += \
    android/AndroidManifest.xml \
    android/res/layout/splash.xml \
    android/res/values/libs.xml \
    android/res/values/strings.xml \
    android/res/values-de/strings.xml \
    android/res/values-el/strings.xml \
    android/res/values-es/strings.xml \
    android/res/values-et/strings.xml \
    android/res/values-fa/strings.xml \
    android/res/values-fr/strings.xml \
    android/res/values-id/strings.xml \
    android/res/values-it/strings.xml \
    android/res/values-ja/strings.xml \
    android/res/values-ms/strings.xml \
    android/res/values-nb/strings.xml \
    android/res/values-nl/strings.xml \
    android/res/values-pl/strings.xml \
    android/res/values-pt-rBR/strings.xml \
    android/res/values-ro/strings.xml \
    android/res/values-rs/strings.xml \
    android/res/values-ru/strings.xml \
    android/res/values-zh-rCN/strings.xml \
    android/res/values-zh-rTW/strings.xml \
    android/src/org/kde/necessitas/ministro/IMinistro.aidl \
    android/src/org/kde/necessitas/ministro/IMinistroCallback.aidl \
    android/src/org/qtproject/qt5/android/bindings/QtActivity.java \
    android/src/org/qtproject/qt5/android/bindings/QtApplication.java \
    android/version.xml \
    android/AndroidManifest.xml \
    android/res/layout/splash.xml \
    android/res/values/libs.xml \
    android/res/values/strings.xml \
    android/res/values-de/strings.xml \
    android/res/values-el/strings.xml \
    android/res/values-es/strings.xml \
    android/res/values-et/strings.xml \
    android/res/values-fa/strings.xml \
    android/res/values-fr/strings.xml \
    android/res/values-id/strings.xml \
    android/res/values-it/strings.xml \
    android/res/values-ja/strings.xml \
    android/res/values-ms/strings.xml \
    android/res/values-nb/strings.xml \
    android/res/values-nl/strings.xml \
    android/res/values-pl/strings.xml \
    android/res/values-pt-rBR/strings.xml \
    android/res/values-ro/strings.xml \
    android/res/values-rs/strings.xml \
    android/res/values-ru/strings.xml \
    android/res/values-zh-rCN/strings.xml \
    android/res/values-zh-rTW/strings.xml \
    android/src/org/kde/necessitas/ministro/IMinistro.aidl \
    android/src/org/kde/necessitas/ministro/IMinistroCallback.aidl \
    android/src/org/qtproject/qt5/android/bindings/QtActivity.java \
    android/src/org/qtproject/qt5/android/bindings/QtApplication.java \
    android/version.xml \
    android/src/org/kde/necessitas/ministro/IMinistro.aidl \
    android/src/org/kde/necessitas/ministro/IMinistroCallback.aidl \
    android/src/org/qtproject/qt5/android/bindings/QtActivity.java \
    android/src/org/qtproject/qt5/android/bindings/QtApplication.java \
    android/version.xml \
    android/res/values-es/strings.xml \
    android/res/values-id/strings.xml \
    android/res/values-ja/strings.xml \
    android/res/values-nl/strings.xml \
    android/res/values-rs/strings.xml \
    android/res/values-de/strings.xml \
    android/res/values-pt-rBR/strings.xml \
    android/res/values-et/strings.xml \
    android/res/layout/splash.xml \
    android/res/values-it/strings.xml \
    android/res/values-nb/strings.xml \
    android/res/values-ro/strings.xml \
    android/res/values-zh-rCN/strings.xml \
    android/res/values-zh-rTW/strings.xml \
    android/res/values-ru/strings.xml \
    android/res/values-fa/strings.xml \
    android/res/values-fr/strings.xml \
    android/res/values-ms/strings.xml \
    android/res/values-el/strings.xml \
    android/res/values/libs.xml \
    android/res/values/strings.xml \
    android/res/values-pl/strings.xml \
    android/AndroidManifest.xml \
    windows/dream.iss

message('Qt modules $$QT')

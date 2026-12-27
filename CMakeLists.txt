cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()
project(vitasnap)
include("${VITASDK}/share/vita.cmake" REQUIRED)
set(VITA_APP_NAME "VitaSnap")
set(VITA_TITLEID  "VSNP00001")
set(VITA_VERSION  "00.99")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -std=gnu11 -Wall")
include_directories(third_party)
add_executable(${PROJECT_NAME} src/main.c src/qr.c
  src/ui.c src/thumb.c src/orient.c src/video.c src/cache.c third_party/debugScreen.c)
target_link_libraries(${PROJECT_NAME} png z jpeg m SceRtc_stub
  SceSysmem_stub SceAvPlayer_stub
  SceDisplay_stub SceCtrl_stub SceNet_stub SceNetCtl_stub SceSysmodule_stub SceKernelThreadMgr_stub)
# UNSAFE = extended permissions, so the app can read ux0:/picture for real (a normal app only sees a private copy).
# The code only ever serves png/jpg/mp4 files from ux0:/picture.
vita_create_self(${PROJECT_NAME}.self ${PROJECT_NAME} UNSAFE)
vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} ${PROJECT_NAME}.self
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
)

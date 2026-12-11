#!/bin/bash
set -e
export PATH=/home/a6l/venv-mesa/bin:$PATH
meson setup /home/a6l/mesa-blitfix-20261002/build-arm64 /home/a6l/mesa-blitfix-20261002/src --cross-file /home/a6l/mesa-a6l/cross.ini --wrap-mode=default -Dplatforms=android -Dplatform-sdk-version=34 -Dandroid-stub=true -Dandroid-libbacktrace=disabled -Dgallium-drivers=freedreno -Dvulkan-drivers= -Dfreedreno-kmds=msm -Degl=enabled -Dgles1=enabled -Dgles2=enabled -Dgbm=disabled -Dglx=disabled -Dllvm=disabled -Dshared-glapi=enabled -Dcpp_rtti=false -Dbuildtype=release -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dandroid-strict=false
ninja -C /home/a6l/mesa-blitfix-20261002/build-arm64 -j6

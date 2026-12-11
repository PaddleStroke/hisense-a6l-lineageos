# SPDX-License-Identifier: Apache-2.0
# A6L (lc2, 29 Sep 2026): libcamera (upstream v0.7.2 + A6L patches 0001-0007) for the ROM: prebuilt ELF modules (Android.bp here)
# + non-ELF data. Inherited by device/hisense/a6l/camera/camera.mk.
LIBCAMERA_A6L_DIR := device/hisense/a6l/camera/libcamera

PRODUCT_PACKAGES += \
    libcamera-base.a6l \
    libcamera.a6l \
    ipa_soft_simple.a6l \
    camera.libcamera.a6l \
    soft_ipa_proxy.a6l

# IPA module signature (checked by IPAManager against the key compiled into libcamera.so -> IPA runs in-process), tuning
# files (IPA config path /vendor/share/libcamera/ipa/simple/<sensor model>.yaml) and the HAL configuration (rotation/location).
PRODUCT_COPY_FILES += \
    $(LIBCAMERA_A6L_DIR)/prebuilt/lib64/libcamera/ipa/ipa_soft_simple.so.sign:$(TARGET_COPY_OUT_VENDOR)/lib64/libcamera/ipa/ipa_soft_simple.so.sign \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/hi846.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/hi846.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/imx576_a6l.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/imx576_a6l.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/s5k3t1.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/s5k3t1.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/uncalibrated.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/uncalibrated.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/imx576_a6l_hwisp.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/imx576_a6l_hwisp.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/s5k3t1_hwisp.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/s5k3t1_hwisp.yaml \
    $(LIBCAMERA_A6L_DIR)/prebuilt/share/libcamera/ipa/simple/hi846_hwisp.yaml:$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/hi846_hwisp.yaml \
    device/hisense/a6l/camera/camera_hal.yaml:$(TARGET_COPY_OUT_VENDOR)/etc/libcamera/camera_hal.yaml

# Camera work of 11 Dec (libcamera 0122-0124): the stock tuning tables (lens shading meshes, ABF noise profiles, white
# balance reference points) that hwisp/tools/extract_stock_tuning.py writes as <tuning>_stock.yaml. They are the
# device maker's data and are not in this repository: the release prep has to put them into the build tree at
# $(A6L_STOCK_TUNING_DIR) (default vendor/hisense/a6l-stock-tuning, relative to the top of the build tree). A table
# that is not there is left out with a warning and the build goes on: libcamera then runs that camera without lens
# shading correction, stock noise profiles and white balance hold, as before these patches.
A6L_STOCK_TUNING_DIR ?= vendor/hisense/a6l-stock-tuning
A6L_STOCK_TUNING_FOUND := $(foreach t,imx576_a6l s5k3t1 hi846,$(wildcard $(A6L_STOCK_TUNING_DIR)/$(t)_stock.yaml))
PRODUCT_COPY_FILES += $(foreach f,$(A6L_STOCK_TUNING_FOUND),$(f):$(TARGET_COPY_OUT_VENDOR)/share/libcamera/ipa/simple/$(notdir $(f)))
ifneq ($(words $(A6L_STOCK_TUNING_FOUND)),3)
$(warning A6L camera: $(words $(A6L_STOCK_TUNING_FOUND)) of 3 stock tuning tables found in $(A6L_STOCK_TUNING_DIR): a camera without its table gets no lens shading correction, stock noise profiles or white balance hold (device/hisense/a6l/camera/libcamera/hwisp/README.md))
endif

# hw_get_module("camera") -> /vendor/lib64/hw/camera.libcamera.so
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.camera=libcamera

# camera-iq-20261008 (round 26, 10 Oct 2026: core r13 = r11 + 0113 state timing + 0115 own tone curve at stream start;
# IPA r12 = r9 + 0114 AWB damping + fast AE; tuning V2f). Round 25: core r11 (0105-0107 colour/LUT/sharpen, 0109 tap-to-focus core, 0111 detail
# enhancer, 0112 soft toe + luma/chroma NR), HAL r9b (0104 two-stream, 0109 AF regions + template-size fix), IPA r9
# (0108 robust continuous AF + 0110 tap-to-focus, signed), tuning V2d. 0106 robust AWB statistics on by default.
PRODUCT_VENDOR_PROPERTIES += \
    persist.vendor.a6l.hwisp.awb=1

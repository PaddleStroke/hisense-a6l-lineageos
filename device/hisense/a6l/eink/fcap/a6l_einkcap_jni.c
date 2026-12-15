// SPDX-License-Identifier: Apache-2.0
/* liba6l_einkcap_jni: the one native call of com.android.server.display.A6lEinkCapture (frameworks/base patch
 * 0011-a6l-eink-fenced-capture.patch; review of 11 Dec 2026, docs/review-20261211/eink.md 5.2 step B).
 * Java has no way to put a HardwareBuffer on a unix socket; the NDK has (AHardwareBuffer_sendHandleToUnixSocket), and
 * the vendor e-ink mirror receives it with AHardwareBuffer_recvHandleFromUnixSocket. The buffer is only borrowed here:
 * no reference is taken or dropped. Loaded lazily by A6lEinkCapture; if it is missing, only the copy transport works. */
#include <errno.h>
#include <jni.h>
#include <android/hardware_buffer.h>
#include <android/hardware_buffer_jni.h>

JNIEXPORT jint JNICALL Java_com_android_server_display_A6lEinkCapture_nativeSendBuffer(JNIEnv *env, jclass clazz, jobject buffer, jint socket_fd) {
    (void)clazz;
    if (!buffer || socket_fd < 0) return -EINVAL;
    AHardwareBuffer *hb = AHardwareBuffer_fromHardwareBuffer(env, buffer);
    if (!hb) return -EINVAL;
    return AHardwareBuffer_sendHandleToUnixSocket(hb, socket_fd);	/* 0, or a negative error */
}

/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fonctions JNI de rover-android (lib.rs, classe fr.rtkc.rover.Core) : enveloppe de
 * rv_android.c, mêmes appels à la JVM que le crate jni 0.21 (get_string, convert_byte_array,
 * byte_array_from_slice, new_string) et mêmes erreurs, rendues par `nativeLastError`. */
#define _POSIX_C_SOURCE 200809L
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rv_android.h"
#include "rover/rv_json.h"

/* Résultat d'un appel du crate jni : faux et le message (`Error` de jni, en `{}`). */
static bool jerr(ge_ds *e, const char *msg)
{
    ge_ds_cat(e, msg);
    return false;
}

/* `check_exception!` */
static bool exc(JNIEnv *env, ge_ds *e)
{
    if ((*env)->ExceptionCheck(env) == JNI_TRUE) return jerr(e, "Java exception was thrown");
    return true;
}

/* `JNIEnv::get_string` puis `String::from` : UTF-8 dans out. */
static bool get_string(JNIEnv *env, jstring s, ge_ds *out, ge_ds *e)
{
    jclass str = (*env)->FindClass(env, "java/lang/String");
    if (!exc(env, e)) return false;
    if (!str) return jerr(e, "Null pointer in FindClass result");
    if (!s) return jerr(e, "Null pointer in get_object_class");
    jclass cls = (*env)->GetObjectClass(env, s);
    jboolean ok = (*env)->IsAssignableFrom(env, cls, str);
    if (!exc(env, e)) return false;
    if (ok != JNI_TRUE) return jerr(e, "JNI call failed: Invalid arguments");
    jboolean copy = JNI_FALSE;
    const char *p = (*env)->GetStringUTFChars(env, s, &copy);
    if (!exc(env, e)) return false;
    if (!p) return jerr(e, "Null pointer in GetStringUTFChars result");
    rva_from_mutf8(p, strlen(p), out);
    (*env)->ReleaseStringUTFChars(env, s, p);
    return true;
}

/* `JNIEnv::new_string` (to_java_cesu8 puis NewStringUTF) : nullptr et l'erreur. */
static jstring new_string(JNIEnv *env, const char *p, size_t n, ge_ds *e)
{
    ge_ds m = {0};
    rva_to_mutf8(p, n, &m);
    ge_ds_ch(&m, 0);
    jstring s = (*env)->NewStringUTF(env, m.s);
    ge_ds_free(&m);
    if (!exc(env, e)) return nullptr;
    if (!s) {
        jerr(e, "Null pointer in NewStringUTF result");
        return nullptr;
    }
    return s;
}

static void fail(ge_ds *e)
{
    rva_set_error(e->s ? e->s : "", e->len);
    ge_ds_free(e);
}

/* Pont désigné par la poignée rendue par `nativeStart` (0 : aucun). */
static rva_bridge *bridge(jlong h, ge_ds *e)
{
    if (h == 0) {
        jerr(e, "rover arrêté");
        return nullptr;
    }
    return (rva_bridge *)(intptr_t)h;
}

JNIEXPORT jlong JNICALL Java_fr_rtkc_rover_Core_nativeStart(JNIEnv *env, jclass cls, jstring config, jstring dir)
{
    (void)cls;
    ge_ds e = {0}, c = {0}, d = {0};
    jlong r = 0;
    if (get_string(env, config, &c, &e) && get_string(env, dir, &d, &e)) {
        ge_ds_ch(&d, 0);
        rva_bridge *b = rva_start(c.s ? c.s : "", c.len, d.s, &e);
        if (b) r = (jlong)(intptr_t)b;
    }
    ge_ds_free(&c);
    ge_ds_free(&d);
    if (!r) fail(&e);
    return r;
}

JNIEXPORT jboolean JNICALL Java_fr_rtkc_rover_Core_nativeAttach(JNIEnv *env, jclass cls, jlong h)
{
    (void)env;
    (void)cls;
    ge_ds e = {0};
    rva_bridge *b = bridge(h, &e);
    if (b && rva_attach(b, &e)) return JNI_TRUE;
    fail(&e);
    return JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_fr_rtkc_rover_Core_nativeFeed(JNIEnv *env, jclass cls, jlong h, jbyteArray data,
                                                                  jint len)
{
    (void)cls;
    ge_ds e = {0};
    if (!data) {
        jerr(&e, "Null pointer in convert_byte_array array argument");
        fail(&e);
        return JNI_FALSE;
    }
    jsize n = (*env)->GetArrayLength(env, data);
    if (!exc(env, &e)) {
        fail(&e);
        return JNI_FALSE;
    }
    uint8_t *v = rv_xmalloc((size_t)n + 1);
    (*env)->GetByteArrayRegion(env, data, 0, n, (jbyte *)v);
    size_t keep = (size_t)n;
    if (len < 0) keep = 0;
    else if ((size_t)len < keep) keep = (size_t)len;
    rva_bridge *b = bridge(h, &e);
    bool ok = b && rva_feed(b, v, keep, &e);
    free(v);
    if (ok) return JNI_TRUE;
    fail(&e);
    return JNI_FALSE;
}

JNIEXPORT jbyteArray JNICALL Java_fr_rtkc_rover_Core_nativeDrain(JNIEnv *env, jclass cls, jlong h, jint timeout_ms)
{
    (void)cls;
    ge_ds e = {0};
    int64_t t = timeout_ms < 0 ? 0 : timeout_ms > 5000 ? 5000 : timeout_ms;
    rva_bridge *b = bridge(h, &e);
    if (!b) {
        fail(&e);
        return nullptr;
    }
    uint8_t *p;
    size_t n;
    if (!rva_drain(b, t, &p, &n)) return nullptr;
    jbyteArray a = (*env)->NewByteArray(env, (jsize)n);
    if (!exc(env, &e) || !a) {
        if (!e.len) jerr(&e, "Null pointer in NewByteArray result");
        free(p);
        fail(&e);
        return nullptr;
    }
    (*env)->SetByteArrayRegion(env, a, 0, (jsize)n, (const jbyte *)p);
    free(p);
    return a;
}

JNIEXPORT void JNICALL Java_fr_rtkc_rover_Core_nativeDetach(JNIEnv *env, jclass cls, jlong h)
{
    (void)env;
    (void)cls;
    ge_ds e = {0};
    rva_bridge *b = bridge(h, &e);
    if (b)
        rva_detach(b);
    else
        fail(&e);
}

static jstring json_out(JNIEnv *env, jlong h, bool status)
{
    ge_ds e = {0};
    rva_bridge *b = bridge(h, &e);
    if (!b) {
        fail(&e);
        return nullptr;
    }
    char *s = status ? rva_status(b) : rva_position(b);
    jstring r = new_string(env, s, strlen(s), &e);
    free(s);
    if (!r) fail(&e);
    return r;
}

JNIEXPORT jstring JNICALL Java_fr_rtkc_rover_Core_nativeStatus(JNIEnv *env, jclass cls, jlong h)
{
    (void)cls;
    return json_out(env, h, true);
}

JNIEXPORT jstring JNICALL Java_fr_rtkc_rover_Core_nativePosition(JNIEnv *env, jclass cls, jlong h)
{
    (void)cls;
    return json_out(env, h, false);
}

JNIEXPORT void JNICALL Java_fr_rtkc_rover_Core_nativeStop(JNIEnv *env, jclass cls, jlong h)
{
    (void)env;
    (void)cls;
    if (h != 0) rva_stop((rva_bridge *)(intptr_t)h);
}

JNIEXPORT jstring JNICALL Java_fr_rtkc_rover_Core_nativeReleve(JNIEnv *env, jclass cls, jstring req)
{
    (void)cls;
    ge_ds e = {0}, q = {0};
    if (!get_string(env, req, &q, &e)) {
        ge_ds_free(&q);
        fail(&e);
        return nullptr;
    }
    size_t n;
    char *r = rva_releve(q.s ? q.s : "", q.len, &n);
    ge_ds_free(&q);
    jstring s = new_string(env, r, n, &e);
    free(r);
    if (!s) fail(&e);
    return s;
}

JNIEXPORT jstring JNICALL Java_fr_rtkc_rover_Core_nativeLastError(JNIEnv *env, jclass cls)
{
    (void)cls;
    size_t n;
    char *m = rva_last_error(&n);
    ge_ds e = {0};
    jstring s = new_string(env, m, n, &e);
    ge_ds_free(&e);
    free(m);
    return s;
}

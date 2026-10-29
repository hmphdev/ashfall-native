#pragma once
#include <GLES3/gl3.h>

#if defined(__ANDROID__)
#include <android/log.h>
#define ASH_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Ashfall", __VA_ARGS__)
#define ASH_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Ashfall", __VA_ARGS__)
#else
#include <cstdio>
#define ASH_LOGI(...) (std::fprintf(stdout, __VA_ARGS__), std::fputc('\n', stdout))
#define ASH_LOGE(...) (std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr))
#endif

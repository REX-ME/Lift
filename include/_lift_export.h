#pragma once
#ifndef LIFT_EXPORT_H
#define LIFT_EXPORT_H

#if defined(_WIN32)
    #if defined(_RCM_SHARED_)
        #if defined(LIFT_EXPORTS)
            #define LIFT_API __declspec(dllexport)
        #else
            #define LIFT_API __declspec(dllimport)
        #endif
    #else
        #define LIFT_API
    #endif
#elif defined(__GNUC__) || defined(__clang__)
    #define LIFT_API __attribute__((visibility("default")))
#else
    #define LIFT_API
#endif

#endif
#pragma once
#include "Layout.h"

#define CLASS_FIELD(type, name, offset)                                                 \
    __declspec(property(get = __get_field_##name, put = __set_field_##name)) type name; \
    type& __get_field_##name() {                                                        \
        return hat::member_at<type>(this, offset);                                      \
    }                                                                                   \
    template<typename T>                                                                \
    void __set_field_##name(const T& value) {                                           \
        hat::member_at<type>(this, offset) = value;                                     \
    }

// A field whose offset is found at run time (see Offsets.h) because it moved between game versions. `offsetExpr` is
// evaluated on every access (it caches); 0 = not found, the field then reads as a null / zero value and writes are dropped.
#define CLASS_FIELD_DYN(type, name, offsetExpr)                                         \
    __declspec(property(get = __get_field_##name, put = __set_field_##name)) type name; \
    type& __get_field_##name() {                                                        \
        static thread_local type none {};                                               \
        const size_t off = (offsetExpr);                                                \
        if (!off) {                                                                     \
            none = {};                                                                  \
            return none;                                                                \
        }                                                                               \
        return hat::member_at<type>(this, off);                                         \
    }                                                                                   \
    template<typename T>                                                                \
    void __set_field_##name(const T& value) {                                           \
        if (const size_t off = (offsetExpr)) hat::member_at<type>(this, off) = value;   \
    }

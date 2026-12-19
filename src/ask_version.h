/**
 * @file        ask_version.h
 * @brief       The version of ask, written by libNIMA from libnima.yml.
 *
 * Change version: in libnima.yml, not this file. libNIMA writes it again on every
 * install, and its editor whenever it saves libnima.yml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ASK_VERSION_H
#define ASK_VERSION_H

#define ASK_VERSION_MAJOR      4
#define ASK_VERSION_MINOR      0
#define ASK_VERSION_PATCH      0

/** The version as one number, for #if ASK_VERSION >= ASK_VERSION_OF(1, 2, 0). */
#define ASK_VERSION_OF(major, minor, patch)  ((major) * 65536UL + (minor) * 256UL + (patch))
#define ASK_VERSION            ASK_VERSION_OF(ASK_VERSION_MAJOR, ASK_VERSION_MINOR, ASK_VERSION_PATCH)

/** The version as text, such as "1.2.0", made from the three numbers. */
#define ASK_VERSION_STRING     ASK_VERSION_TEXT(ASK_VERSION_MAJOR) "." \
                               ASK_VERSION_TEXT(ASK_VERSION_MINOR) "." \
                               ASK_VERSION_TEXT(ASK_VERSION_PATCH)
#define ASK_VERSION_TEXT(x)    ASK_VERSION_TEXT_(x)
#define ASK_VERSION_TEXT_(x)   #x

#endif /* ASK_VERSION_H */

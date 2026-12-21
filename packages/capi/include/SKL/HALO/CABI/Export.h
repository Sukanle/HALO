/*
 * Copyright 2026 Sukanle(https://github.com/Sukanle)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#ifndef SKL_HALO_CABI_EXPORT_H
#define SKL_HALO_CABI_EXPORT_H

#define HALO_CAPI_BEGIN extern "C" {
#define HALO_CAPI_END }

#ifdef __cplusplus
#  define HALO_CAPI_EXTERN extern "C"
#else
#  define HALO_CAPI_EXTERN
#endif

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(HALO_CAPI_BUILDING)
#    define HALO_CAPI_API __declspec(dllexport)
#  else
#    define HALO_CAPI_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define HALO_CAPI_API __attribute__((visibility("default")))
#else
#  define HALO_CAPI_API
#endif

#endif /* SKL_HALO_CABI_EXPORT_H */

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

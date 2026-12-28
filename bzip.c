#include "../python/py_common.h"
#include <zx.h>
#define ZIRAN_ZIP_API static
#include "../zip/bzip.c"

/* Keep the member boundary visible to the Python layer. */
static Value bz_transform_bytes(Value unpack, Value args) {
  Value data = py_contiguous_bytes(zx_get(args, 0));
  if (!py_is_bytes(data)) {
    py_throw_val("TypeError", zx_join("a bytes-like object is required, not '",
                                      py_type_name(data), "'"));
  }
  size_t length, used = 0, size = 0;
  uint8_t *buffer = py_bytes_data(data, &length);
  ZcStatus status;
  uint8_t *result =
      zx_truth(unpack)
          ? zc_bunzip_member(buffer, length, UINT32_MAX, &size, &used, &status)
          : zc_bzip(buffer, length, (int)zx_number(zx_get(args, 1)), &size, &status);
  free(buffer);
  if (!result) {
    if (status == ZC_TRUNCATED) {
      py_throw("ValueError",
               "Compressed data ended before the end-of-stream marker was reached");
    }
    if (status == ZC_INVALID) {
      py_throw("OSError", "Invalid data stream");
    }
    py_throw("MemoryError", "Insufficient memory");
  }
  Value bytes = py_make_bytes(result, size);
  free(result);
  if (zx_truth(unpack)) {
    return py_tuple_from_array(zx_list(bytes, (double)used));
  }
  return bytes;
}

/* Only owned byte strings survive a call. No live C allocation or address
 * escapes to a Python stream that might be collected without flushing. */
static Value bz_feed_writer(Value buffer, Value args) {
  ZcBzWrite state = {0};
  Value saved = zx_get(buffer, "saved"), pending = zx_get(buffer, "pending");
  Value data = py_contiguous_bytes(zx_get(args, 0));
  if (!py_is_bytes(data)) {
    py_throw_val("TypeError", zx_join("a bytes-like object is required, not '",
                                      py_type_name(data), "'"));
  }
  if (py_absent(saved)) {
    state.level = (unsigned)zx_number(zx_get(buffer, "level"));
  } else {
    char *p = zxv_utf8(saved);
    if (!p) {
      py_throw("MemoryError", "Insufficient memory");
    }
    memcpy(&state, p, sizeof state);
    free(p);
  }
  size_t length, n;
  uint8_t *src = py_bytes_data(data, &length);
  if (state.size) {
    state.block = (uint8_t *)zxv_utf8(pending);
    if (!state.block) {
      free(src);
      py_throw("MemoryError", "Insufficient memory");
    }
  }
  int finish = zx_truth(zx_get(args, 1));
  ZcStatus status;
  uint8_t *result = zc_bzip_write(&state, src, length, finish, &n, &status);
  free(src);
  if (!result) {
    free(state.block);
    py_throw("MemoryError", "Insufficient memory");
  }
  zx_set(buffer, "pending",
         state.size ? zxv_bytes_from(state.block, state.size) : zx_null());
  free(state.block);
  state.block = NULL;
  zx_set(buffer, "saved", zxv_bytes_from(&state, sizeof state));
  Value output = py_make_bytes(result, n);
  free(result);
  return output;
}

static Value bz_feed_reader(Value buffer, Value args) {
  ZcBzRead state = {0};
  Value saved = zx_get(buffer, "saved");
  if (!py_absent(saved)) {
    char *p = zxv_utf8(saved);
    if (!p) {
      py_throw("MemoryError", "Insufficient memory");
    }
    memcpy(&state, p, sizeof state);
    free(p);
  }
  size_t length, n, used;
  uint8_t *src = py_bytes_data(zx_get(args, 0), &length);
  ZcStatus status;
  uint8_t *result = zc_bzip_read(&state, src, length, UINT32_MAX, &n, &used, &status);
  free(src);
  if (!result) {
    if (status == ZC_TRUNCATED) {
      return zx_null();
    }
    if (status == ZC_INVALID) {
      py_throw("OSError", "Invalid data stream");
    }
    py_throw("MemoryError", "Insufficient memory");
  }
  zx_set(buffer, "saved", zxv_bytes_from(&state, sizeof state));
  Value output = py_make_bytes(result, n);
  free(result);
  return py_tuple_from_array(zx_list(output, (double)used, zx_bool(state.finished)));
}

static Value bz_stream(Value decode, Value args) {
  Value state = zx_props("level", zx_get(args, 0));
  if (zx_truth(decode)) {
    return zxv_bind(bz_feed_reader, state);
  }
  return zxv_bind(bz_feed_writer, state);
}

static void zx_module_init(void) {
  zxv_export("writer", zxv_bind(bz_stream, zx_bool(0)));
  zxv_export("reader", zxv_bind(bz_stream, zx_bool(1)));
  zxv_export("pack", zxv_bind(bz_transform_bytes, zx_bool(0)));
  zxv_export("unpack", zxv_bind(bz_transform_bytes, zx_bool(1)));
}

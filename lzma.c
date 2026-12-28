#include "../python/py_common.h"
#include <zx.h>
#define ZIRAN_ZIP_API static
#include "../zip/xz.c"

static ZcLzOptions lz_python_options(Value args) {
  Value a = zx_get(args, 2);
  ZcLzOptions o = {0};
  o.dictionary = (uint32_t)zx_number(zx_get(a, 0));
  o.lc = (unsigned)zx_number(zx_get(a, 1));
  o.lp = (unsigned)zx_number(zx_get(a, 2));
  o.pb = (unsigned)zx_number(zx_get(a, 3));
  o.delta = (unsigned)zx_number(zx_get(a, 4));
  o.mode = (unsigned)zx_number(zx_get(a, 5));
  o.finder = (unsigned)zx_number(zx_get(a, 6));
  o.nice = (unsigned)zx_number(zx_get(a, 7));
  o.depth = (unsigned)zx_number(zx_get(a, 8));
  return o;
}

/* Keep codec errors separate from allocation failure. Only the Python layer
 * knows whether invalid data follows an already complete member. */
static Value lz_py_decode(Value context, Value args) {
  (void)context;
  ZcLzFormat fmt = (ZcLzFormat)zx_number(zx_get(args, 1));
  ZcLzOptions o = lz_python_options(args);
  size_t len, n, used;
  size_t cap = (size_t)zx_number(zx_get(args, 3));
  uint32_t memory_limit = (uint32_t)zx_number(zx_get(args, 4));
  size_t skip = (size_t)zx_number(zx_get(args, 5));
  uint8_t *data = py_bytes_data(zx_get(args, 0), &len);
  ZcStatus status;
  uint8_t *p = lz_prefix(data, len, fmt, &o, cap, memory_limit, 1, &n, &used, &status);
  free(data);
  Value out = zx_null();
  if (p) {
    if (skip <= n) {
      out = py_make_bytes(p + skip, n - skip);
    } else {
      status = ZC_INVALID;
    }
    free(p);
  }
  return py_tuple_from_array(zx_list(out, (double)used, (int)status));
}

/* Produce complete independent XZ blocks. The Python writer keeps the small
 * index records, the input for one unfinished block and no native pointers. */
static Value lz_py_encode(Value context, Value args) {
  (void)context;
  ZcLzFormat fmt = (ZcLzFormat)zx_number(zx_get(args, 1));
  ZcLzOptions o = lz_python_options(args);
  unsigned check = (unsigned)zx_number(zx_get(args, 3));
  int op = (int)zx_number(zx_get(args, 4));
  if (!lz_options(&o) || !xz_known_check(check)) {
    py_throw("ValueError", "Invalid LZMA options");
  }
  size_t len;
  uint8_t *src = py_bytes_data(zx_get(args, 0), &len);
  LzBytes b = {.limit = SIZE_MAX}, records = {.limit = SIZE_MAX};
  if (!op) {
    b.data = zc_lz_encode(src, len, fmt, &o, check, &b.size, &b.error);
  } else if (op == 1) {
    xz_header(&b, check);
  } else if (op == 2) {
    xz_block_header(&b, &o);
  } else if (op == 3) {
    b.error = xz_write_block(&b, src, len, &o, check, &records);
  } else if (op == 4) {
    LzBytes index = {.data = src, .size = len};
    xz_index(&b, (size_t)zx_number(zx_get(args, 5)), &index, check);
  } else if (op == 5) {
    lz_put(&b, lz_props(&o));
    xz_put_int(&b, o.dictionary);
    for (unsigned i = 0; i < 8; ++i) {
      lz_put(&b, 255);
    }
  } else {
    b.error = ZC_INVALID;
  }
  free(src);
  if (b.error || records.error) {
    free(b.data);
    free(records.data);
    py_throw("MemoryError", "Insufficient memory");
  }
  Value out = py_make_bytes(b.data, b.size);
  free(b.data);
  if (op == 3) {
    Value record = py_make_bytes(records.data, records.size);
    free(records.data);
    return py_tuple_from_array(zx_list(out, record));
  }
  return out;
}

static void zx_module_init(void) {
  zxv_export("encode", zxv_bind(lz_py_encode, zx_null()));
  zxv_export("decode", zxv_bind(lz_py_decode, zx_null()));
}

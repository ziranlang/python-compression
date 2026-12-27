/* The portable codec implementations also back ziran/zip's zlib entry. */
#include "../python/py_common.h"
#include <zx.h>
#include <stdio.h>
/* The SDK's streaming zlib header includes the same ziran/zip sources
 * with their private helper names prefixed. Keep gzip's direct entry small. */
#ifdef ZIRAN_C_ZLIB_H
#define Output __c_zip_Output
#define append __c_zip_append
#define write32 __c_zip_write32
#else
#define ZIRAN_ZIP_API static
#include "../zip/codecs.c"
#include "../zip/deflate.c"
#endif

/* Each entry owns one exception type. gzip.compress shares zlib.error for
 * invalid compression levels, while container errors derive from OSError. */
static Value codec_error;
static Value level_error;

static Value new_codec_error(Value name, Value args) {
  Value kw;
  py_split_args(args, &kw);
  if (!py_absent(kw) && zx_length(zxv_keys(kw))) {
    py_throw_val("TypeError", zx_join(name, "() takes no keyword arguments"));
  }
  Value value = zxv_invoke_values(zx_get(codec_error, "__base__"), args);
  zx_set(value, "$type", codec_error);
  zx_set(value, "kind", name);
  return value;
}

/* Importing zlib for a checksum should not construct every exception class.
 * Resolve the actual shared base on first inspection or construction. */
static Value codec_base(Value name, Value args) {
  (void)args;
  Value registry = zxv_import("ziran/python/exception_registry.c", "registry");
  return zxv_get(zx_get(registry, "types"), name);
}

static Value define_codec_error(const char *module, const char *name,
                                const char *base) {
  codec_error = zxv_bind(new_codec_error, zx(name));
  zx_set(codec_error, "kind", name);
  zx_set(codec_error, "__name__", name);
  zx_set(codec_error, "__module__", module);
  zxv_define_property(codec_error, zx("__base__"),
                      zx_props("get", zxv_bind(codec_base, zx(base))));
  return codec_error;
}

/* gzip reports the first one or two bytes using Python bytes-literal quoting. */
static Value bad_magic(Value data) {
  size_t count = zx_length(data) > 1 ? 2 : 1;
  unsigned first = zx_number(zx_get(data, 0));
  unsigned last = zx_number(zx_get(data, count - 1));
  char quote =
      (first == '\'' || last == '\'') && first != '"' && last != '"' ? '"' : '\'';
  char text[12] = {'b', quote};
  size_t at = 2;
  for (size_t i = 0; i < count; i++) {
    unsigned byte = i ? last : first;
    if (byte == (unsigned)quote || byte == '\\') {
      text[at++] = '\\';
      text[at++] = byte;
    } else if (byte == '\t' || byte == '\n' || byte == '\r') {
      text[at++] = '\\';
      text[at++] = byte == '\t' ? 't' : byte == '\n' ? 'n' : 'r';
    } else if (byte < 32 || byte > 126) {
      const char *hex = "0123456789abcdef";
      text[at++] = '\\';
      text[at++] = 'x';
      text[at++] = hex[byte >> 4];
      text[at++] = hex[byte & 15];
    } else {
      text[at++] = byte;
    }
  }
  text[at++] = quote;
  text[at] = 0;
  return zx_join("Not a gzipped file (", text, ")");
}

static void decode_failure(Value data, int gzip, ZcFormat format, ZcStatus status) {
  size_t size = zx_length(data);
  if (gzip) {
    if (size < 2 || zx_number(zx_get(data, 0)) != 31 ||
        zx_number(zx_get(data, 1)) != 139) {
      zxv_throw(zxv_call1(codec_error, bad_magic(data)));
    }
    if (size < 10 || status == ZC_TRUNCATED) {
      py_throw("EOFError",
               "Compressed file ended before the end-of-stream marker was reached");
    }
    if (zx_number(zx_get(data, 2)) != 8) {
      zxv_throw(zxv_call1(codec_error, zx("Unknown compression method")));
    }
  } else if (format == ZC_ZLIB) {
    if (size >= 2) {
      unsigned cmf = zx_number(zx_get(data, 0));
      unsigned flg = zx_number(zx_get(data, 1));
      if ((cmf * 256 + flg) % 31) {
        zxv_throw(
            zxv_call1(codec_error,
                      zx("Error -3 while decompressing data: incorrect header check")));
      }
      if ((cmf & 15) != 8) {
        zxv_throw(zxv_call1(
            codec_error,
            zx("Error -3 while decompressing data: unknown compression method")));
      }
      if (cmf > 120) {
        zxv_throw(zxv_call1(
            codec_error, zx("Error -3 while decompressing data: invalid window size")));
      }
    }
    if (size < 3) {
      zxv_throw(zxv_call1(
          codec_error,
          zx("Error -5 while decompressing data: incomplete or truncated stream")));
    }
  }
  zxv_throw(zxv_call1(codec_error, zx("invalid compressed data")));
}

/* Python permits NUL padding between members. Preserve the boundaries for
 * BufferedReader so a single raw read never leaks into the next member. */
static Value decode_members(Value data, Value members, size_t limit) {
  size_t size;
  uint8_t *input = py_bytes_data(data, &size);
  Output combined = {.limit = limit};
  size_t at = 0;
  while (at < size) {
    size_t length = 0;
    ZcGzipMember info;
    ZcStatus status;
    uint8_t *part = zc_gunzip_member(
        input + at, size - at, combined.limit - combined.size, &length, &info, &status);
    if (!part) {
      free(combined.data);
      free(input);
      if (status == ZC_LIMIT && limit < UINT32_MAX) {
        return zx_null();
      }
      if (status == ZC_MEMORY || status == ZC_LIMIT) {
        py_throw("MemoryError", "decompression failed");
      }
      if (info.trailer) {
        if (info.crc == info.expected_crc) {
          zxv_throw(zx_call(codec_error, "Incorrect length of data produced"));
        }
        if (py_absent(members)) {
          zxv_throw(zx_call(codec_error, "CRC check failed"));
        }
        char message[72];
        snprintf(message, sizeof message, "CRC check failed 0x%x != 0x%x",
                 (unsigned)info.expected_crc, (unsigned)info.crc);
        zxv_throw(zx_call(codec_error, message));
      }
      Value remaining = at ? zxv_new_bytes(zxv_range(data, at, size - at)) : data;
      decode_failure(remaining, 1, ZC_GZIP, status);
    }
    if (!combined.data) {
      combined.data = part;
      combined.cap = combined.size = length;
    } else {
      int ok = !length || append(&combined, part, length);
      free(part);
      if (!ok) {
        free(input);
        free(combined.data);
        py_throw("MemoryError", "decompression failed");
      }
    }
    if (!py_absent(members)) {
      zxv_append(members, zx_list((double)combined.size, (double)info.mtime));
    }
    at += info.consumed;
    while (at < size && !input[at]) {
      at++;
    }
  }
  free(input);
  Value result = py_make_bytes(combined.data, combined.size);
  free(combined.data);
  return result;
}

static Value decode_gzip(Value data, Value members) {
  return decode_members(data, members, UINT32_MAX);
}

static int option_int(Value value) {
  double number = zx_number(value);
  if (!zxv_is_number(value) || !(number >= -2147483648.0 && number <= 2147483647.0) ||
      floor(number) != number) {
    py_throw("TypeError", "integer option required");
  }
  return (int)number;
}

static Value transform(Value mode, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  Value data = py_require_arg(args, n, 0, kw, "data");
  int gzip = zx_number(mode) >= 2;
  int unpack = (int)zx_number(mode) & 1;
  ZcFormat format = gzip ? ZC_GZIP : ZC_ZLIB;
  data = py_contiguous_bytes(data);
  if (!py_is_bytes(data)) {
    py_throw("TypeError", "a bytes-like object is required");
  }
  int level = -1;
  if (!unpack) {
    level = option_int(
        py_arg(args, n, 1, kw, gzip ? "compresslevel" : "level", zx(gzip ? 9 : -1)));
    if (level < -1 || level > 9) {
      zxv_throw(zxv_call1(level_error, zx("Bad compression level")));
    }
  }
  if (!gzip) {
    int bits = option_int(py_arg(args, n, unpack ? 1 : 2, kw, "wbits", zx(15)));
    if (bits == -15) {
      format = ZC_DEFLATE;
    } else if (bits == 31) {
      format = ZC_GZIP;
    } else if (unpack && bits == 47) {
      format = zx_length(data) && zx_number(zx_get(data, 0)) == 31 ? ZC_GZIP : ZC_ZLIB;
    } else if (bits != 15 && !(unpack && bits == 0)) {
      zxv_throw(zxv_call1(codec_error, zx("unsupported window size")));
    }
    if (unpack && option_int(py_arg(args, n, 2, kw, "bufsize", zx(16384))) < 0) {
      py_throw("ValueError", "bufsize must be non-negative");
    }
  }
  unsigned mtime = 0;
  if (gzip && !unpack) {
    Value stamp = py_arg(args, n, 2, kw, "mtime", zx_null());
    double seconds = py_absent(stamp) ? zxv_now() / 1000.0 : zx_number(stamp);
    if (!(seconds >= 0 && seconds < 4294967296.0)) {
      py_throw("OverflowError", "mtime out of range");
    }
    mtime = (unsigned)seconds;
  }
  if (gzip && unpack) {
    return decode_gzip(data, zx_null());
  }
  size_t size, length = 0;
  uint8_t *input = py_bytes_data(data, &size);
  ZcStatus status = ZC_OK;
  uint8_t *output;
  if (!unpack) {
    output = zc_compress(format, input, size, level, &length);
  } else {
    output = zc_decompress(format, input, size, UINT32_MAX, &length);
  }
  free(input);
  if (!output) {
    if (!unpack || status == ZC_MEMORY) {
      py_throw("MemoryError", unpack ? "decompression failed" : "compression failed");
    }
    decode_failure(data, gzip, format, status);
  }
  if (gzip && !unpack) {
    write32(output + 4, mtime);
    output[8] = level == 9 ? 2 : level == 1 ? 4 : 0;
  }
  Value bytes = py_make_bytes(output, length);
  free(output);
  return bytes;
}

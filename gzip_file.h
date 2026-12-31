#include "../python/py_members.h"

/* BufferedIOBase supplies readinto, line iteration helpers, unsupported
 * operations and their exception identities. Keep the compressed file separate
 * from its uncompressed cursor, including when the caller owns the file. */
static Value gzip_type;

static Value gzip_stream(Value self) {
  Value file = zx_get(self, "fileobj");
  if (py_absent(file)) {
    py_throw("ValueError", "I/O operation on closed file");
  }
  return file;
}

static int writing(Value self) {
  return zx_equal(zx_get(self, "mode"), "wb");
}

static void wrong_mode(const char *op, int read) {
  Value types = zxv_import("ziran/python/exceptions.c", "types");
  zxv_throw(zx_call(zx_get(types, "OSError"), 9,
                    zx_join(op, read ? "() on write-only GzipFile object"
                                     : "() on read-only GzipFile object")));
}

static Value gzip_capability(Value context, Value args) {
  (void)args;
  return context;
}

static Value gzip_fileno(Value self, Value args) {
  (void)args;
  return zx_method(gzip_stream(self), "fileno");
}

static Value gzip_raw_read(Value context, Value args) {
  Value self = zx_get(context, 0), raw = zx_get(context, 1);
  Value members = zx_get(context, 2), read = zx_get(context, 3);
  double pos = zx_number(zx_method(raw, "tell"));
  double count = zx_number(zx_get(args, 0));
  int index = (int)zx_number(zx_get(context, 4));
  if (index && pos < zx_number(zx_get(zx_get(members, index - 1), 0))) {
    index = 0;
  }
  for (; index < zx_length(members); index++) {
    Value member = zx_get(members, index);
    double remaining = zx_number(zx_get(member, 0)) - pos;
    if (remaining > 0 || index + 1 == zx_length(members)) {
      zx_set(context, 4, index);
      zx_set(self, "mtime", zx_get(member, 1));
      return zx_call(read, remaining < count ? remaining : count);
    }
  }
  return py_make_bytes(NULL, 0);
}

static Value gzip_input(Value self) {
  Value buffer = zx_get(self, "$buffer");
  if (py_absent(buffer)) {
    Value packed = zx_method(gzip_stream(self), "read"), members = zx_array();
    Value data = decode_gzip(packed, members);
    Value raw = zx_call(zxv_import("ziran/python-io/io.c", "BytesIO"), data);
    Value context = zx_list(self, raw, members, zx_get(raw, "read"), 0);
    zx_set(raw, "read", zxv_bind(gzip_raw_read, context));
    buffer = zx_call(zxv_import("ziran/python-io/io.c", "BufferedReader"), raw);
    zx_set(self, "$buffer", buffer);
    zx_set(self, "$members", members);
    zx_set(self, "$size", zx_length(data));
  }
  return buffer;
}

static Value gzip_read(Value context, Value args) {
  Value self = zx_get(context, 0), op = zx_get(context, 1), kw;
  gzip_stream(self);
  int peek = zx_equal(op, "peek"), single = zx_equal(op, "read1");
  const char *names[] = {peek ? "n" : "size"};
  size_t n = py_split_args(args, &kw);
  py_validate_keywords(kw, n, names, 1);
  if (n > 1) {
    py_throw("TypeError", "expected at most one size");
  }
  Value count = peek ? py_require_arg(args, n, 0, kw, "n")
                     : py_arg(args, n, 0, kw, "size", zx(-1));
  if (writing(self)) {
    if (zx_equal(op, "readline")) {
      zxv_throw(zx_call(zxv_import("ziran/python-io/io.c", "UnsupportedOperation"),
                        "readline"));
    }
    wrong_mode(peek ? "peek" : single ? "read1" : "read", 1);
  }
  if (!peek && zx_equal(count, 0)) {
    return py_make_bytes(NULL, 0);
  }
  Value buffer = gzip_input(self);
  return zx_call(zx_get(buffer, op), count);
}

static Value gzip_next(Value self, Value args) {
  (void)args;
  Value line = zx_method(self, "readline");
  if (!zx_length(line)) {
    py_throw("StopIteration", "");
  }
  return line;
}

static Value gzip_tell(Value self, Value args) {
  (void)args;
  gzip_stream(self);
  if (writing(self)) {
    return zx_get(self, "$size");
  }
  Value buffer = zx_get(self, "$buffer");
  return py_absent(buffer) ? zx(0) : zx_method(buffer, "tell");
}

static Value gzip_rewind(Value self, Value args) {
  (void)args;
  if (writing(self)) {
    py_throw("OSError", "Can't rewind in write mode");
  }
  zx_method(self, "seek", 0);
  return zx_null();
}

static Value gzip_seek(Value self, Value args) {
  Value kw;
  size_t n = py_split_args(args, &kw);
  const char *names[] = {"offset", "whence"};
  py_validate_keywords(kw, n, names, 2);
  if (n > 2) {
    py_throw("TypeError", "seek() takes at most two arguments");
  }
  double position = option_int(py_require_arg(args, n, 0, kw, "offset"));
  int whence = option_int(py_arg(args, n, 1, kw, "whence", zx(0)));
  Value previous = gzip_tell(self, zx_array());
  if (whence == 1) {
    position += zx_number(previous);
  }
  if (writing(self)) {
    if (whence != 0 && whence != 1) {
      py_throw("ValueError", "Seek from end not supported");
    }
    double gap = position - zx_number(previous);
    if (gap < 0) {
      py_throw("OSError", "Negative seek in write mode");
    }
    while (gap > 0) {
      double part = gap > 32768 ? 32768 : gap;
      zx_method(self, "write", zxv_new_bytes(zx(part)));
      gap -= part;
    }
    return previous;
  }
  if (whence < 0 || whence > 2) {
    py_throw("ValueError", "invalid whence");
  }
  if (whence != 2 && position <= 0 && py_absent(zx_get(self, "$buffer"))) {
    return zx(0);
  }
  Value buffer = gzip_input(self);
  double end = zx_number(zx_get(self, "$size"));
  if (whence == 2) {
    position += end;
  }
  position = position < 0 ? 0 : position > end ? end : position;
  // Seeking forward consumes the bytes up to the target. At a boundary
  // the next timestamp only becomes visible on the following read.
  Value members = zx_get(self, "$members");
  for (int i = 0; position > 0 && i < zx_length(members); i++) {
    Value member = zx_get(members, i);
    if (position <= zx_number(zx_get(member, 0))) {
      zx_set(self, "mtime", zx_get(member, 1));
      break;
    }
  }
  return zx_method(buffer, "seek", position);
}

/* A sync flush terminates a non-final DEFLATE block on a byte boundary.
 * The trailer at close covers every block, including those already sent. */
static void gzip_emit(Value self, int final) {
  Value file = gzip_stream(self), buffer = zx_get(self, "$buffer");
  size_t n, length = 0;
  uint8_t *data = py_bytes_data(zx_method(buffer, "getvalue"), &n);
  uint32_t crc = ziran_zip_crc32((uint32_t)zx_number(zx_get(self, "$crc")), data, n);
  uint8_t *packed =
      zc_deflate_block(data, n, (int)zx_number(zx_get(self, "$level")), final, &length);
  free(data);
  if (!packed) {
    py_throw("MemoryError", "compression failed");
  }
  Value bytes = py_make_bytes(packed, length);
  free(packed);
  zx_method(file, "write", bytes);
  if (final) {
    uint8_t trailer[8];
    write32(trailer, crc);
    write32(trailer + 4, (uint32_t)(uint64_t)zx_number(zx_get(self, "$size")));
    zx_method(file, "write", py_make_bytes(trailer, 8));
  }
  zx_set(self, "$crc", (double)crc);
  zx_method(buffer, "seek", 0);
  zx_method(buffer, "truncate", 0);
}

static Value gzip_write(Value self, Value args) {
  gzip_stream(self);
  if (!writing(self)) {
    wrong_mode("write", 0);
  }
  Value kw;
  size_t n = py_split_args(args, &kw);
  const char *names[] = {"data"};
  py_validate_keywords(kw, n, names, 1);
  if (n > 1) {
    py_throw("TypeError", "write() takes one argument");
  }
  Value data = py_require_arg(args, n, 0, kw, "data");
  Value written = zx_method(zx_get(self, "$buffer"), "write", data);
  zx_set(self, "$size", zx_number(zx_get(self, "$size")) + zx_number(written));
  return written;
}

static Value gzip_flush(Value self, Value args) {
  Value file = gzip_stream(self), kw;
  size_t n = py_split_args(args, &kw);
  const char *names[] = {"zlib_mode"};
  py_validate_keywords(kw, n, names, 1);
  if (n > 1) {
    py_throw("TypeError", "flush() takes at most one argument");
  }
  if (writing(self)) {
    int mode = option_int(py_arg(args, n, 0, kw, "zlib_mode", zx(2)));
    if (mode != 0 && mode != 2 && mode != 3) {
      py_throw("ValueError", "unsupported zlib flush mode");
    }
    if (mode) {
      gzip_emit(self, 0);
    }
    zx_method(file, "flush");
  }
  return zx_null();
}

static Value gzip_finish(Value self, Value args) {
  (void)args;
  if (writing(self)) {
    gzip_emit(self, 1);
  }
  return zx_null();
}

static Value gzip_close(Value self, Value args) {
  (void)args;
  if (zx_truth(zx_get(self, "closed"))) {
    return zx_null();
  }
  Value outcome = zxv_protect(zxv_bind(gzip_finish, self));
  Value owned = zx_get(self, "myfileobj");
  zx_set(self, "fileobj", zx_null());
  zx_set(self, "myfileobj", zx_null());
  zx_set(self, "$buffer", zx_null());
  zx_set(self, "$members", zx_null());
  zx_set(self, "closed", zx_bool(1));
  if (!py_absent(owned)) {
    zx_method(owned, "close");
  }
  if (!zx_truth(zx_get(outcome, 0))) {
    zxv_throw(zx_get(outcome, 1));
  }
  return zx_null();
}

static int gzip_name_char(Value name, int i) {
  return py_is_bytes(name) ? (int)zx_number(zx_get(name, i))
                           : (int)zx_char_code(name, i);
}

static Value gzip_write_header(Value self, Value args) {
  (void)args;
  Value name = zx_get(self, "name"), stamp = zx_get(self, "$stamp");
  int level = (int)zx_number(zx_get(self, "$level"));
  int end = zx_length(name), start = end;
  while (start && gzip_name_char(name, start - 1) != '/') {
    start--;
  }
  if (end - start >= 3 && gzip_name_char(name, end - 3) == '.' &&
      gzip_name_char(name, end - 2) == 'g' && gzip_name_char(name, end - 1) == 'z') {
    end -= 3;
  }
  for (int i = start; i < end; i++) {
    if (gzip_name_char(name, i) > 255) {
      end = start;
    }
  }
  double seconds = py_absent(stamp) ? zxv_now() / 1000.0 : zx_number(stamp);
  if (!(seconds >= 0 && seconds < 4294967296.0)) {
    py_throw("OverflowError", "mtime out of range");
  }
  uint8_t header[10] = {
      31, 139, 8, end > start ? 8 : 0, 0, 0, 0, 0, level == 9 ? 2 : level == 1 ? 4 : 0,
      255};
  write32(header + 4, (unsigned)seconds);
  Value data = py_to_array(py_make_bytes(header, 10));
  if (end > start) {
    for (int i = start; i < end; i++) {
      zxv_append(data, zx(gzip_name_char(name, i)));
    }
    zxv_append(data, zx(0));
  }
  return zx_method(gzip_stream(self), "write", zxv_new_bytes(data));
}

static Value gzip_file(Value unused, Value args) {
  (void)unused;
  Value kw;
  size_t n = py_split_args(args, &kw);
  const char *names[] = {"filename", "mode", "compresslevel", "fileobj", "mtime"};
  py_validate_keywords(kw, n, names, 5);
  if (n > 5) {
    py_throw("TypeError", "GzipFile takes at most five arguments");
  }
  Value path = py_arg(args, n, 0, kw, "filename", zx_null());
  Value mode = py_arg(args, n, 1, kw, "mode", zx_null());
  Value level = py_arg(args, n, 2, kw, "compresslevel", zx(9));
  Value file = py_arg(args, n, 3, kw, "fileobj", zx_null());
  Value stamp = py_arg(args, n, 4, kw, "mtime", zx_null());
  int own = py_absent(file);
  if (py_absent(mode) && !own) {
    mode = zx_get(file, "mode");
  }
  if (py_absent(mode)) {
    mode = zx("rb");
  }
  if (!zxv_is_string(mode)) {
    py_throw("TypeError", "mode must be a string");
  }
  if (zxv_find(mode, zx("t"), 0) >= 0 || zxv_find(mode, zx("U"), 0) >= 0) {
    py_throw_val("ValueError", zx_join("Invalid mode: '", mode, "'"));
  }
  if (zx_length(mode) && zxv_find(mode, zx("b"), 0) < 0) {
    mode = zx_join(mode, "b");
  }
  int write = zx_equal(mode, "wb") || zx_equal(mode, "ab") || zx_equal(mode, "xb");
  if (!write && !zx_equal(mode, "rb")) {
    py_throw_val("ValueError", zx_join("Invalid mode: '", mode, "'"));
  }
  if (write && (option_int(level) < -1 || option_int(level) > 9)) {
    py_throw("ValueError", "Invalid initialization option");
  }
  if (!py_absent(path) && !py_absent(zx_get(path, "__fspath__"))) {
    path = zx_method(path, "__fspath__");
  }
  if (py_absent(path) && !own) {
    path = zx_get(file, "name");
    if (!zxv_is_string(path) && !py_is_bytes(path)) {
      path = zx("");
    }
  }
  Value self = zx_call(zx_get(gzip_type, "__base__"));
  zx_set(self, "$type", gzip_type);
  zx_set(self, "name", path);
  zx_set(self, "mode", write ? "wb" : "rb");
  zx_set(self, "$level", level);
  zx_set(self, "$stamp", stamp);
  zx_set(self, "$size", 0);
  zx_set(self, "$crc", 0);
  if (write) {
    zx_set(self, "$buffer", zx_call(zxv_import("ziran/python-io/io.c", "BytesIO")));
  } else {
    zx_set(self, "mtime", zx_null());
  }
  zx_set(self, "readable", zxv_bind(gzip_capability, zx_bool(!write)));
  zx_set(self, "writable", zxv_bind(gzip_capability, zx_bool(write)));
  zx_set(self, "seekable", zxv_bind(gzip_capability, zx_bool(1)));
  for (const char **p = (const char *[]){"read", "read1", "peek", "readline", NULL}; *p;
       p++) {
    zx_set(self, *p, zxv_bind(gzip_read, zx_list(self, *p)));
  }
  zx_set(self, "fileno", zxv_bind(gzip_fileno, self));
  zx_set(self, "tell", zxv_bind(gzip_tell, self));
  zx_set(self, "seek", zxv_bind(gzip_seek, self));
  zx_set(self, "rewind", zxv_bind(gzip_rewind, self));
  zx_set(self, "write", zxv_bind(gzip_write, self));
  zx_set(self, "flush", zxv_bind(gzip_flush, self));
  zx_set(self, "close", zxv_bind(gzip_close, self));
  zx_set(self, "__exit__", zx_get(self, "close"));
  zx_set(self, "__iter__", zx_get(self, "__enter__"));
  zx_set(self, "__next__", zxv_bind(gzip_next, self));
  if (own) {
    file = zx_call(zxv_import("ziran/python/builtin_io.c", "open"), path, mode);
  }
  zx_set(self, "fileobj", file);
  zx_set(self, "myfileobj", own ? file : zx_null());
  if (write) {
    Value outcome = zxv_protect(zxv_bind(gzip_write_header, self));
    if (!zx_truth(zx_get(outcome, 0))) {
      if (own) {
        zx_method(file, "close");
      }
      zxv_throw(zx_get(outcome, 1));
    }
  }
  return self;
}

static Value gzip_text(Value request, Value args) {
  (void)args;
  return zxv_call(zxv_import("ziran/python-io/io.c", "TextIOWrapper"), request);
}

static Value gzip_open(Value unused, Value args) {
  (void)unused;
  Value kw;
  size_t n = py_split_args(args, &kw);
  const char *names[] = {"filename", "mode",   "compresslevel",
                         "encoding", "errors", "newline"};
  py_validate_keywords(kw, n, names, 6);
  if (n > 6) {
    py_throw("TypeError", "open() takes at most six arguments");
  }
  Value path = py_require_arg(args, n, 0, kw, "filename");
  Value mode = py_arg(args, n, 1, kw, "mode", zx("rb"));
  Value level = py_arg(args, n, 2, kw, "compresslevel", zx(9));
  Value options = zx_array();
  int text = zxv_find(mode, zx("t"), 0) >= 0;
  if (text && zxv_find(mode, zx("b"), 0) >= 0) {
    py_throw_val("ValueError", zx_join("Invalid mode: '", mode, "'"));
  }
  for (int i = 3; i < 6; i++) {
    Value v = py_arg(args, n, i, kw, names[i], zx_null());
    if (!text && !py_absent(v)) {
      py_throw_val("ValueError",
                   zx_join("Argument '", names[i], "' not supported in binary mode"));
    }
    zx_set(options, i - 2, v);
  }
  Value file = zx_null();
  if (!zxv_is_string(path) && !py_is_bytes(path) &&
      py_absent(zx_get(path, "__fspath__"))) {
    if (py_absent(zx_get(path, "read")) && py_absent(zx_get(path, "write"))) {
      py_throw("TypeError", "filename must be a str or bytes object, or a file");
    }
    file = path;
    path = zx_null();
  }
  Value binary =
      zx_call(gzip_type, path, zxv_replace_all(mode, zx("t"), zx("")), level, file);
  if (!text) {
    return binary;
  }
  zx_set(options, 0, binary);
  Value outcome = zxv_protect(zxv_bind(gzip_text, options));
  if (!zx_truth(zx_get(outcome, 0))) {
    zx_method(binary, "close");
    zxv_throw(zx_get(outcome, 1));
  }
  return zx_get(outcome, 1);
}

static Value gzip_file_type(void) {
  static const char *const methods[] = {
      "close",     "detach", "fileno",     "flush",    "isatty",    "peek",
      "read",      "read1",  "readable",   "readinto", "readinto1", "readline",
      "readlines", "rewind", "seek",       "seekable", "tell",      "truncate",
      "writable",  "write",  "writelines", NULL};
  static const char *const fields[] = {"closed", "mtime", NULL};
  gzip_type = zxv_bind(gzip_file, zx_null());
  zx_set(gzip_type, "__name__", "GzipFile");
  zx_set(gzip_type, "__module__", "gzip");
  zx_set(gzip_type, "__base__", zxv_import("ziran/python-io/io.c", "BufferedIOBase"));
  zx_set(gzip_type, "myfileobj", zx_null());
  py_class_members(gzip_type, methods, fields);
  return gzip_type;
}

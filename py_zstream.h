/* Use the SDK's C99 zlib for both directions. A Python stream may be
 * abandoned at any point. Keep only its live, bounded codec state in the
 * closure between calls, so that collection also releases unfinished streams.
 * No C allocation or address is owned by a Python object. */
#define PY_ZBUF 16384
#define PY_ZMEM 8

static Value stream_bytes(Value data) {
  Value buffer = py_contiguous_bytes(data);
  if (!py_is_bytes(buffer)) {
    py_throw_val("TypeError", zx_join("a bytes-like object is required, not '",
                                      py_type_name(data), "'"));
  }
  return buffer;
}

static void stream_failure(int status, const char *operation, Value message) {
  if (status == Z_MEM_ERROR) {
    py_throw("MemoryError", "Out of memory");
  }
  if (status == Z_STREAM_ERROR) {
    message = zx("inconsistent stream state");
  }
  Value text = zx_join("Error ", py_digits(status), " while ", operation);
  if (!py_absent(message)) {
    text = zx_join(text, ": ", message);
  }
  zxv_throw(zxv_call1(level_error, text));
}

/* The portable codec rebuilds the match index for each block. All pending
 * bytes have been drained on return, so neither that index nor the output
 * queue is part of a checkpoint. The inflater's window is a circular buffer. */
static void stream_save(Value state, z_stream *s, int decode) {
  zx_set(state, "input", (double)s->total_in);
  zx_set(state, "output", (double)s->total_out);
  zx_set(state, "adler", (double)s->adler);
  zx_set(state, "type", s->data_type);
  if (decode) {
    struct __c_inflater *d = __c_decoder(s);
    d->owner = NULL;
    zx_set(state, "codec", zxv_bytes_from(d, offsetof(struct __c_inflater, history)));
    d->owner = s;
    zx_set(state, "window", d->used ? zxv_bytes_from(d->history, d->used) : zx_null());
    inflateEnd(s);
  } else {
    struct __c_deflater *d = __c_encoder(s);
    d->owner = NULL;
    zx_set(state, "codec", zxv_bytes_from(d, offsetof(struct __c_deflater, queue)));
    d->owner = s;
    zx_set(state, "window", zxv_bytes_from(d->data, d->history + d->size));
    deflateEnd(s);
  }
}

static int stream_restore(Value state, z_stream *s, int decode) {
  int status = decode ? inflateInit(s) : deflateInit(s, Z_DEFAULT_COMPRESSION);
  if (status != Z_OK) {
    return status;
  }
  s->total_in = zx_number(zx_get(state, "input"));
  s->total_out = zx_number(zx_get(state, "output"));
  s->adler = zx_number(zx_get(state, "adler"));
  s->data_type = zx_number(zx_get(state, "type"));
  Value codec = zx_get(state, "codec"), window = zx_get(state, "window");
  char *fields = zxv_utf8(codec);
  char *data = py_absent(window) ? NULL : zxv_utf8(window);
  if (!fields || (!data && !py_absent(window))) {
    status = Z_MEM_ERROR;
  } else if (decode) {
    struct __c_inflater *d = __c_decoder(s);
    memcpy(d, fields, offsetof(struct __c_inflater, history));
    d->owner = s;
    if (d->used) {
      d->history = s->zalloc(s->opaque, 1, 1u << d->bits);
      if (d->history) {
        memcpy(d->history, data, d->used);
      } else {
        status = Z_MEM_ERROR;
      }
    }
  } else {
    struct __c_deflater *d = __c_encoder(s);
    memcpy(d, fields, offsetof(struct __c_deflater, queue));
    d->owner = s;
    memcpy(d->data, data, d->history + d->size);
  }
  free(fields);
  free(data);
  return status;
}

static void stream_tail(Value state, z_stream *s, int status) {
  if (status == Z_STREAM_END) {
    zx_set(state, "eof", zx_bool(1));
    if (s->avail_in) {
      Value prev = zx_get(state, "unused_data");
      Value added = py_make_bytes(s->next_in, s->avail_in);
      if (zx_length(prev)) {
        Value all = zxv_new_bytes(zx(zx_length(prev) + s->avail_in));
        zx_method(all, "set", prev);
        zx_method(all, "set", added, zx_length(prev));
        added = all;
      }
      zx_set(state, "unused_data", added);
    }
  }
  if ((status != Z_STREAM_END && s->avail_in) ||
      zx_length(zx_get(state, "unconsumed_tail"))) {
    zx_set(state, "unconsumed_tail", py_make_bytes(s->next_in, s->avail_in));
  }
}

static Value stream_run(Value state, Value data, int flush, int mode, size_t limit,
                        size_t chunk) {
  int decode = zx_truth(zx_get(state, "decode"));
  const char *operation = decode  ? "decompressing data"
                          : flush ? "flushing"
                                  : "compressing data";
  if (py_absent(zx_get(state, "codec"))) {
    if (decode && flush) {
      return zxv_new_bytes(zx(0));
    }
    stream_failure(Z_STREAM_ERROR, operation, zx_null());
  }
  /* An initial buffer size is a hint. Do not reserve more than the default
   * before the stream has produced any output. */
  if (chunk > PY_ZBUF) {
    chunk = PY_ZBUF;
  }
  size_t size;
  Bytef *input = py_bytes_data(data, &size);
  z_stream s = {0};
  int status = stream_restore(state, &s, decode);
  s.next_in = input;
  s.avail_in = size;
  Bytef *output = NULL;
  size_t produced = 0;
  int setting = 0;
  while (status == Z_OK || status == Z_BUF_ERROR) {
    size_t room = chunk < limit - produced ? chunk : limit - produced;
    Bytef *more = realloc(output, produced + room);
    if (!more) {
      status = Z_MEM_ERROR;
      break;
    }
    output = more;
    s.next_out = more + produced;
    s.avail_out = room;
    status = decode ? inflate(&s, mode) : deflate(&s, mode);
    produced += room - s.avail_out;
    if (status == Z_NEED_DICT && !py_absent(zx_get(state, "dictionary"))) {
      size_t length;
      Bytef *dict = py_bytes_data(zx_get(state, "dictionary"), &length);
      status = inflateSetDictionary(&s, dict, length);
      free(dict);
      if (status != Z_OK) {
        setting = 1;
        break;
      }
      continue;
    }
    if (s.avail_out || produced == limit) {
      break;
    }
    if (chunk <= UINT32_MAX / 2) {
      chunk *= 2;
    }
  }
  /* inflate remembers its first diagnostic even after entering its error
   * state, where subsequent calls return Z_DATA_ERROR without setting msg. */
  if (status == Z_DATA_ERROR && s.msg) {
    zx_set(state, "diagnostic", s.msg);
  }
  Value message = status == Z_DATA_ERROR ? zx_get(state, "diagnostic") : zx_null();
  if (decode && !setting && status != Z_MEM_ERROR) {
    stream_tail(state, &s, status);
  }
  free(input);
  if (status == Z_MEM_ERROR || (status == Z_STREAM_END && (!decode || flush))) {
    if (decode) {
      inflateEnd(&s);
    } else {
      deflateEnd(&s);
    }
    zx_set(state, "codec", zx_null());
    zx_set(state, "window", zx_null());
  } else {
    stream_save(state, &s, decode);
  }
  int failed = status != Z_OK && status != Z_STREAM_END && status != Z_BUF_ERROR;
  if (setting || status == Z_MEM_ERROR || (failed && (!flush || !decode))) {
    free(output);
    stream_failure(status, setting ? "setting zdict" : operation,
                   setting ? zx("invalid input data") : message);
  }
  Value bytes = py_make_bytes(output, produced);
  free(output);
  return bytes;
}

static Value stream_feed(Value state, Value args) {
  int decode = zx_truth(zx_get(state, "decode"));
  Value kw;
  size_t n = py_split_args(args, &kw);
  if (!n || n > (decode ? 2 : 1)) {
    py_throw("TypeError", "invalid number of stream arguments");
  }
  const char *names[] = {"max_length"};
  py_validate_keywords(kw, n - 1, names, decode ? 1 : 0);
  Value data = stream_bytes(zx_get(args, 0));
  int limit = decode ? option_int(py_arg(args, n, 1, kw, "max_length", zx(0))) : 0;
  if (limit < 0) {
    py_throw("ValueError", "max_length must be non-negative");
  }
  return stream_run(state, data, 0, Z_NO_FLUSH, limit ? (size_t)limit : UINT32_MAX,
                    PY_ZBUF);
}

static Value stream_flush(Value state, Value args) {
  int decode = zx_truth(zx_get(state, "decode"));
  Value kw;
  size_t n = py_split_args(args, &kw);
  py_validate_keywords(kw, n, NULL, 0);
  if (n > 1) {
    py_throw("TypeError", "flush() takes at most one argument");
  }
  int parameter = n ? option_int(zx_get(args, 0)) : decode ? PY_ZBUF : Z_FINISH;
  if (decode) {
    if (parameter <= 0) {
      py_throw("ValueError", "length must be greater than zero");
    }
    return stream_run(state, zx_get(state, "unconsumed_tail"), 1, Z_FINISH, UINT32_MAX,
                      parameter);
  }
  Value empty = zxv_new_bytes(zx(0));
  return parameter == Z_NO_FLUSH
             ? empty
             : stream_run(state, empty, 1, parameter, UINT32_MAX, PY_ZBUF);
}

static Value stream_object(Value state);

static Value stream_copy(Value state, Value args) {
  if (zx_length(args)) {
    py_throw("TypeError", "copy() takes no arguments");
  }
  if (py_absent(zx_get(state, "codec"))) {
    py_throw("ValueError", "Inconsistent stream state");
  }
  /* The immutable checkpoint and byte strings may be shared. Each call
   * replaces the changed fields in its own record. */
  Value copy = zx_object(), keys = zxv_keys(state);
  for (size_t i = 0; i < zx_length(keys); i++) {
    Value key = zx_get(keys, i);
    zxv_set(copy, key, zxv_get(state, key));
  }
  return stream_object(copy);
}

static Value stream_field(Value context, Value args) {
  (void)args;
  return zxv_get(zx_get(context, 0), zx_get(context, 1));
}

static Value stream_object(Value state) {
  Value self = zx_props("copy", zxv_bind(stream_copy, state), "flush",
                        zxv_bind(stream_flush, state));
  if (zx_truth(zx_get(state, "decode"))) {
    zx_set(self, "decompress", zxv_bind(stream_feed, state));
    const char *fields[] = {"eof", "unused_data", "unconsumed_tail"};
    for (size_t i = 0; i < 3; i++) {
      Value getter = zxv_bind(stream_field, zx_list(state, fields[i]));
      zxv_define_property(self, zx(fields[i]), zx_props("get", getter));
    }
  } else {
    zx_set(self, "compress", zxv_bind(stream_feed, state));
  }
  return self;
}

static Value make_stream(Value decompressing, Value args) {
  int decode = zx_truth(decompressing);
  const char *encode_names[] = {"level",    "method",   "wbits",
                                "memLevel", "strategy", "zdict"};
  const char *decode_names[] = {"wbits", "zdict"};
  Value kw;
  size_t n = py_split_args(args, &kw), count = decode ? 2 : 6;
  if (n > count) {
    py_throw("TypeError", "too many arguments");
  }
  py_validate_keywords(kw, n, decode ? decode_names : encode_names, count);
  int bits = option_int(py_arg(args, n, decode ? 0 : 2, kw, "wbits", zx(MAX_WBITS)));
  Value dictionary = py_arg(args, n, count - 1, kw, "zdict", zx_undefined());
  if (!zx_equal(dictionary, zx_undefined())) {
    dictionary = py_contiguous_bytes(dictionary);
    if (decode && !py_is_bytes(dictionary)) {
      py_throw("TypeError", "zdict argument must support the buffer protocol");
    }
    dictionary = stream_bytes(dictionary);
  }
  z_stream s = {0};
  int status;
  if (decode) {
    status = inflateInit2(&s, bits);
  } else {
    int level = option_int(py_arg(args, n, 0, kw, "level", zx(Z_DEFAULT_COMPRESSION)));
    int method = option_int(py_arg(args, n, 1, kw, "method", zx(Z_DEFLATED)));
    int memory = option_int(py_arg(args, n, 3, kw, "memLevel", zx(PY_ZMEM)));
    int strategy =
        option_int(py_arg(args, n, 4, kw, "strategy", zx(Z_DEFAULT_STRATEGY)));
    status = deflateInit2(&s, level, method, bits, memory, strategy);
  }
  if (status == Z_MEM_ERROR) {
    stream_failure(status, "initializing", zx_null());
  }
  if (status != Z_OK) {
    py_throw("ValueError", "Invalid initialization option");
  }
  if (!py_absent(dictionary) && (!decode || bits < 0)) {
    size_t length;
    Bytef *bytes = py_bytes_data(dictionary, &length);
    status = decode ? inflateSetDictionary(&s, bytes, length)
                    : deflateSetDictionary(&s, bytes, length);
    free(bytes);
    if (status != Z_OK) {
      if (decode) {
        inflateEnd(&s);
      } else {
        deflateEnd(&s);
      }
      py_throw("ValueError", "Invalid dictionary");
    }
    dictionary = zx_undefined();
  }
  Value state = zx_props("decode", decompressing, "dictionary", dictionary);
  if (decode) {
    zx_set(state, "eof", zx_bool(0));
    zx_set(state, "unused_data", zxv_new_bytes(zx(0)));
    zx_set(state, "unconsumed_tail", zxv_new_bytes(zx(0)));
  }
  stream_save(state, &s, decode);
  return stream_object(state);
}

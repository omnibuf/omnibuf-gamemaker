/// @description Lazy header-hop OmniBuf Opaque view and in-place field splicing.

/// @function OmniBufOpaque(_buf, _start, _end)
/// @param {Id.Buffer} _buf
/// @param {Real} [_start=0]
/// @param {Real} [_end=-1]
function OmniBufOpaque(_buf, _start = 0, _end = -1) constructor {
    buf = _buf;
    start_pos = _start;
    end_pos = (_end < 0) ? buffer_get_size(_buf) : _end;

    /// @function find_field(_field_num)
    /// @param {Real} _field_num
    /// @return {Struct|Undefined} { wire_type, tag_pos, payload_pos, end_pos }
    static find_field = function(_field_num) {
        var _found = undefined;
        var _pos = start_pos;
        while (_pos < end_pos) {
            var _tag_pos = _pos;
            var _b0 = buffer_peek(buf, _pos, buffer_u8);
            var _fnum = 0;
            var _wt = 0;
            if ((_b0 & 1) != 0) {
                /* Fast inline 1-byte tag path (fields 1..7) */
                _fnum = _b0 >> 5;
                _wt = (_b0 >> 1) & 0x0F;
                _pos += 1;
            } else {
                var _tr = omnibuf_read_varint(buf, _pos, end_pos);
                if (!_tr.ok) {
                    return undefined;
                }
                var _tag = _tr.value.value;
                if (_tag < int64(0)) {
                    return undefined;
                }
                _fnum = real(_tag >> int64(4));
                _wt = real(_tag & int64(0x0F));
                if (_fnum < 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
                    return undefined;
                }
                _pos = _tr.value.next_pos;
            }
            var _payload_pos = _pos;
            var _next_pos = _pos;
            if (_wt == OMNIBUF_WIRE_BOOL_FALSE || _wt == OMNIBUF_WIRE_BOOL_TRUE) {
                _next_pos = _pos;
            } else if (_wt == OMNIBUF_WIRE_UINT || _wt == OMNIBUF_WIRE_SINT) {
                if (_pos >= end_pos) {
                    return undefined;
                }
                var _vb0 = buffer_peek(buf, _pos, buffer_u8);
                if ((_vb0 & 1) != 0) {
                    _next_pos = _pos + 1;
                } else if ((_vb0 & 2) != 0) {
                    _next_pos = _pos + 2;
                } else if ((_vb0 & 4) != 0) {
                    _next_pos = _pos + 4;
                } else if (_vb0 == 0) {
                    _next_pos = _pos + 9;
                } else {
                    return undefined;
                }
                if (_next_pos > end_pos) {
                    return undefined;
                }
            } else if (_wt >= OMNIBUF_WIRE_STRING && _wt <= OMNIBUF_WIRE_EXTENDED) {
                if (_pos >= end_pos) {
                    return undefined;
                }
                var _lb0 = buffer_peek(buf, _pos, buffer_u8);
                if ((_lb0 & 1) != 0) {
                    var _blen1 = _lb0 >> 1;
                    if (_wt == OMNIBUF_WIRE_EXTENDED && _blen1 < 1) {
                        return undefined;
                    }
                    _next_pos = _pos + 1 + _blen1;
                    if (_next_pos > end_pos) {
                        return undefined;
                    }
                } else {
                    var _skip_ld = omnibuf_skip_value_fast(buf, _pos, end_pos, _wt);
                    if (!_skip_ld.ok) {
                        return undefined;
                    }
                    _next_pos = _skip_ld.value;
                }
            } else {
                var _skip = omnibuf_skip_value_fast(buf, _pos, end_pos, _wt);
                if (!_skip.ok) {
                    return undefined;
                }
                _next_pos = _skip.value;
            }
            if (_fnum == _field_num) {
                _found = {
                    field_num: _fnum,
                    wire_type: _wt,
                    tag_pos: _tag_pos,
                    payload_pos: _payload_pos,
                    end_pos: _next_pos
                };
            }
            _pos = _next_pos;
        }
        return _found;
    };

    /// @function has_field(_field_num)
    static has_field = function(_field_num) {
        return !is_undefined(find_field(_field_num));
    };

    /// @function get_uint(_field_num, _default)
    static get_uint = function(_field_num, _default = int64(0)) {
        var _f = find_field(_field_num);
        if (is_undefined(_f) || _f.wire_type != OMNIBUF_WIRE_UINT) {
            return _default;
        }
        var _vr = omnibuf_read_varint(buf, _f.payload_pos, _f.end_pos);
        return _vr.ok ? _vr.value.value : _default;
    };

    /// @function get_sint(_field_num, _default)
    static get_sint = function(_field_num, _default = int64(0)) {
        var _f = find_field(_field_num);
        if (is_undefined(_f) || _f.wire_type != OMNIBUF_WIRE_SINT) {
            return _default;
        }
        var _vr = omnibuf_read_varint(buf, _f.payload_pos, _f.end_pos);
        return _vr.ok ? omnibuf_zigzag_decode(_vr.value.value) : _default;
    };

    /// @function get_bool(_field_num, _default)
    static get_bool = function(_field_num, _default = false) {
        var _f = find_field(_field_num);
        if (is_undefined(_f)) {
            return _default;
        }
        if (_f.wire_type == OMNIBUF_WIRE_BOOL_TRUE) {
            return true;
        }
        if (_f.wire_type == OMNIBUF_WIRE_BOOL_FALSE) {
            return false;
        }
        return _default;
    };

    /// @function get_f64(_field_num, _default)
    static get_f64 = function(_field_num, _default = 0.0) {
        var _f = find_field(_field_num);
        if (is_undefined(_f) || _f.wire_type != OMNIBUF_WIRE_FLOAT64) {
            return _default;
        }
        return buffer_peek(buf, _f.payload_pos, buffer_f64);
    };

    /// @function get_string(_field_num, _default)
    static get_string = function(_field_num, _default = "") {
        var _f = find_field(_field_num);
        if (is_undefined(_f) || _f.wire_type != OMNIBUF_WIRE_STRING) {
            return _default;
        }
        var _lr = omnibuf_read_varint(buf, _f.payload_pos, _f.end_pos);
        if (!_lr.ok || _lr.value.value < int64(0)) {
            return _default;
        }
        var _slen = real(_lr.value.value);
        var _sstart = _lr.value.next_pos;
        if (_slen < 0 || _sstart + _slen > _f.end_pos || !omnibuf_is_valid_utf8(buf, _sstart, _slen)) {
            return _default;
        }
        return omnibuf_read_utf8_string(buf, _sstart, _slen);
    };

    /// @function get_submsg(_field_num)
    /// @return {Struct|Undefined} Child OmniBufOpaque view without copying bytes
    static get_submsg = function(_field_num) {
        var _f = find_field(_field_num);
        if (is_undefined(_f) || _f.wire_type != OMNIBUF_WIRE_SUBMSG) {
            return undefined;
        }
        var _lr = omnibuf_read_varint(buf, _f.payload_pos, _f.end_pos);
        if (!_lr.ok || _lr.value.value < int64(0)) {
            return undefined;
        }
        var _mlen = real(_lr.value.value);
        var _mstart = _lr.value.next_pos;
        if (_mlen < 0 || _mstart + _mlen > _f.end_pos) {
            return undefined;
        }
        return new OmniBufOpaque(buf, _mstart, _mstart + _mlen);
    };

    /// @function splice_raw(_field_num, _repl_buf, _repl_len)
    /// @param {Real} _field_num
    /// @param {Id.Buffer} _repl_buf Buffer holding complete replacement field bytes (tag + payload)
    /// @param {Real} _repl_len Byte length in _repl_buf (0 removes the field)
    /// @return {Id.Buffer} New buffer containing the spliced OmniBuf packet
    static splice_raw = function(_field_num, _repl_buf, _repl_len) {
        var _out = buffer_create(max(64, (end_pos - start_pos) + _repl_len), buffer_grow, 1);
        var _emitted = false;
        var _copy_start = start_pos;
        var _pos = start_pos;

        while (_pos < end_pos) {
            var _tag_pos = _pos;
            var _tr = omnibuf_read_varint(buf, _pos, end_pos);
            if (!_tr.ok) {
                break;
            }
            var _tag = _tr.value.value;
            if (_tag < int64(0)) {
                break;
            }
            var _fnum = real(_tag >> int64(4));
            var _wt = real(_tag & int64(0x0F));
            if (_fnum < 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
                break;
            }
            var _skip = omnibuf_skip_value_fast(buf, _tr.value.next_pos, end_pos, _wt);
            if (!_skip.ok) {
                break;
            }
            if (_fnum == _field_num) {
                var _chunk = _tag_pos - _copy_start;
                if (_chunk > 0) {
                    var _dst_pos = buffer_tell(_out);
                    if (buffer_get_size(_out) < _dst_pos + _chunk) {
                        buffer_resize(_out, _dst_pos + _chunk);
                    }
                    buffer_copy(buf, _copy_start, _chunk, _out, _dst_pos);
                    buffer_seek(_out, buffer_seek_start, _dst_pos + _chunk);
                }
                if (!_emitted && _repl_len > 0) {
                    var _dst_r = buffer_tell(_out);
                    if (buffer_get_size(_out) < _dst_r + _repl_len) {
                        buffer_resize(_out, _dst_r + _repl_len);
                    }
                    buffer_copy(_repl_buf, 0, _repl_len, _out, _dst_r);
                    buffer_seek(_out, buffer_seek_start, _dst_r + _repl_len);
                    _emitted = true;
                }
                _copy_start = _skip.value;
            }
            _pos = _skip.value;
        }

        var _tail = end_pos - _copy_start;
        if (_tail > 0) {
            var _dst_t = buffer_tell(_out);
            if (buffer_get_size(_out) < _dst_t + _tail) {
                buffer_resize(_out, _dst_t + _tail);
            }
            buffer_copy(buf, _copy_start, _tail, _out, _dst_t);
            buffer_seek(_out, buffer_seek_start, _dst_t + _tail);
        }
        if (!_emitted && _repl_len > 0) {
            var _dst_e = buffer_tell(_out);
            if (buffer_get_size(_out) < _dst_e + _repl_len) {
                buffer_resize(_out, _dst_e + _repl_len);
            }
            buffer_copy(_repl_buf, 0, _repl_len, _out, _dst_e);
            buffer_seek(_out, buffer_seek_start, _dst_e + _repl_len);
        }
        buffer_resize(_out, max(1, buffer_tell(_out)));
        buffer_seek(_out, buffer_seek_start, 0);
        return _out;
    };
}

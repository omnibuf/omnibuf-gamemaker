/// @description OmniBuf v1 DRAFT-1 wire constants, TZCNT prefix-varints, ZigZag, strict UTF-8, and result helpers.

#macro OMNIBUF_SPEC_VERSION "v1 DRAFT-1"
#macro OMNIBUF_MAX_NESTING_DEPTH 32
#macro OMNIBUF_MAX_FIELD_NUM 536870911
#macro OMNIBUF_FIELD0_TAG_BYTE 0x19

#macro OMNIBUF_WIRE_UINT 0
#macro OMNIBUF_WIRE_SINT 1
#macro OMNIBUF_WIRE_BOOL_FALSE 2
#macro OMNIBUF_WIRE_BOOL_TRUE 3
#macro OMNIBUF_WIRE_FIXED32 4
#macro OMNIBUF_WIRE_FIXED64 5
#macro OMNIBUF_WIRE_SFIXED32 6
#macro OMNIBUF_WIRE_SFIXED64 7
#macro OMNIBUF_WIRE_FLOAT32 8
#macro OMNIBUF_WIRE_FLOAT64 9
#macro OMNIBUF_WIRE_STRING 10
#macro OMNIBUF_WIRE_BYTES 11
#macro OMNIBUF_WIRE_SUBMSG 12
#macro OMNIBUF_WIRE_ARRAY 13
#macro OMNIBUF_WIRE_MAP 14
#macro OMNIBUF_WIRE_EXTENDED 15

/// @function omnibuf_ok(_value)
/// @param {Any} _value
/// @return {Struct}
function omnibuf_ok(_value) {
    return {
        ok: true,
        value: _value,
        error: ""
    };
}

/// @function omnibuf_err(_message)
/// @param {String} _message
/// @return {Struct}
function omnibuf_err(_message) {
    return {
        ok: false,
        value: undefined,
        error: _message
    };
}

/// @function omnibuf_zigzag_encode(_n)
/// @param {Int64} _n
/// @return {Int64}
function omnibuf_zigzag_encode(_n) {
    var _v = int64(_n);
    var _shifted = _v << int64(1);
    if (_v < int64(0)) {
        return _shifted ^ int64(-1);
    }
    return _shifted;
}

/// @function omnibuf_zigzag_decode(_u)
/// @param {Int64} _u
/// @return {Int64}
function omnibuf_zigzag_decode(_u) {
    var _v = int64(_u);
    var _half = (_v >> int64(1)) & int64(0x7FFFFFFFFFFFFFFF);
    if ((_v & int64(1)) != int64(0)) {
        return -_half - int64(1);
    }
    return _half;
}

/// @function omnibuf_varint_size(_v)
/// @param {Int64} _v
/// @return {Real}
function omnibuf_varint_size(_v) {
    var _u = int64(_v);
    if (_u >= int64(0) && _u <= int64(127)) {
        return 1;
    }
    if (_u >= int64(0) && _u <= int64(16383)) {
        return 2;
    }
    if (_u >= int64(0) && _u <= int64(536870911)) {
        return 4;
    }
    return 9;
}

/// @function omnibuf_write_varint(_buf, _v)
/// @param {Id.Buffer} _buf
/// @param {Int64} _v
/// @return {Real} Number of bytes written
function omnibuf_write_varint(_buf, _v) {
    var _u = int64(_v);
    if (_u >= int64(0) && _u <= int64(127)) {
        buffer_write(_buf, buffer_u8, real((_u << int64(1)) | int64(1)));
        return 1;
    }
    if (_u >= int64(0) && _u <= int64(16383)) {
        var _w2 = (_u << int64(2)) | int64(2);
        buffer_write(_buf, buffer_u8, real(_w2 & int64(0xFF)));
        buffer_write(_buf, buffer_u8, real((_w2 >> int64(8)) & int64(0xFF)));
        return 2;
    }
    if (_u >= int64(0) && _u <= int64(536870911)) {
        var _w4 = (_u << int64(3)) | int64(4);
        buffer_write(_buf, buffer_u8, real(_w4 & int64(0xFF)));
        buffer_write(_buf, buffer_u8, real((_w4 >> int64(8)) & int64(0xFF)));
        buffer_write(_buf, buffer_u8, real((_w4 >> int64(16)) & int64(0xFF)));
        buffer_write(_buf, buffer_u8, real((_w4 >> int64(24)) & int64(0xFF)));
        return 4;
    }
    buffer_write(_buf, buffer_u8, 0);
    buffer_write(_buf, buffer_u8, real(_u & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(8)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(16)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(24)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(32)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(40)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(48)) & int64(0xFF)));
    buffer_write(_buf, buffer_u8, real((_u >> int64(56)) & int64(0xFF)));
    return 9;
}

/// @function omnibuf_read_varint(_buf, _pos, _end)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _end
/// @return {Struct} Result containing { value: int64, next_pos: real }
function omnibuf_read_varint(_buf, _pos, _end) {
    if (_pos >= _end) {
        return omnibuf_err("omnibuf: truncated varint");
    }
    var _b0 = buffer_peek(_buf, _pos, buffer_u8);
    if ((_b0 & 1) != 0) {
        return omnibuf_ok({
            value: int64(_b0 >> 1),
            next_pos: _pos + 1
        });
    }
    if ((_b0 & 2) != 0) {
        if (_pos + 2 > _end) {
            return omnibuf_err("omnibuf: truncated 2-byte varint");
        }
        var _b1 = buffer_peek(_buf, _pos + 1, buffer_u8);
        var _u16 = _b0 | (_b1 << 8);
        return omnibuf_ok({
            value: int64(_u16 >> 2),
            next_pos: _pos + 2
        });
    }
    if ((_b0 & 4) != 0) {
        if (_pos + 4 > _end) {
            return omnibuf_err("omnibuf: truncated 4-byte varint");
        }
        var _w = int64(_b0)
            | (int64(buffer_peek(_buf, _pos + 1, buffer_u8)) << int64(8))
            | (int64(buffer_peek(_buf, _pos + 2, buffer_u8)) << int64(16))
            | (int64(buffer_peek(_buf, _pos + 3, buffer_u8)) << int64(24));
        return omnibuf_ok({
            value: (_w >> int64(3)) & int64(0x1FFFFFFF),
            next_pos: _pos + 4
        });
    }
    if (_b0 == 0) {
        if (_pos + 9 > _end) {
            return omnibuf_err("omnibuf: truncated 9-byte varint");
        }
        var _u64 = int64(buffer_peek(_buf, _pos + 1, buffer_u8))
            | (int64(buffer_peek(_buf, _pos + 2, buffer_u8)) << int64(8))
            | (int64(buffer_peek(_buf, _pos + 3, buffer_u8)) << int64(16))
            | (int64(buffer_peek(_buf, _pos + 4, buffer_u8)) << int64(24))
            | (int64(buffer_peek(_buf, _pos + 5, buffer_u8)) << int64(32))
            | (int64(buffer_peek(_buf, _pos + 6, buffer_u8)) << int64(40))
            | (int64(buffer_peek(_buf, _pos + 7, buffer_u8)) << int64(48))
            | (int64(buffer_peek(_buf, _pos + 8, buffer_u8)) << int64(56));
        return omnibuf_ok({
            value: _u64,
            next_pos: _pos + 9
        });
    }
    return omnibuf_err("omnibuf: reserved varint prefix");
}

/// @function omnibuf_write_tag(_buf, _field_num, _wire_type)
/// @param {Id.Buffer} _buf
/// @param {Real} _field_num
/// @param {Real} _wire_type
/// @return {Real}
function omnibuf_write_tag(_buf, _field_num, _wire_type) {
    var _tag = (int64(_field_num) << int64(4)) | int64(_wire_type & 0x0F);
    return omnibuf_write_varint(_buf, _tag);
}

/// @function omnibuf_is_valid_utf8(_buf, _pos, _len)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _len
/// @return {Bool}
function omnibuf_is_valid_utf8(_buf, _pos, _len) {
    var _i = 0;
    while (_i < _len) {
        var _c = buffer_peek(_buf, _pos + _i, buffer_u8);
        if (_c < 0x80) {
            _i += 1;
        } else if ((_c & 0xE0) == 0xC0) {
            if (_c < 0xC2 || _i + 1 >= _len) {
                return false;
            }
            var _c1 = buffer_peek(_buf, _pos + _i + 1, buffer_u8);
            if ((_c1 & 0xC0) != 0x80) {
                return false;
            }
            _i += 2;
        } else if ((_c & 0xF0) == 0xE0) {
            if (_i + 2 >= _len) {
                return false;
            }
            var _c1 = buffer_peek(_buf, _pos + _i + 1, buffer_u8);
            var _c2 = buffer_peek(_buf, _pos + _i + 2, buffer_u8);
            if ((_c1 & 0xC0) != 0x80 || (_c2 & 0xC0) != 0x80) {
                return false;
            }
            if (_c == 0xE0 && _c1 < 0xA0) {
                return false;
            }
            if (_c == 0xED && _c1 >= 0xA0) {
                return false;
            }
            _i += 3;
        } else if ((_c & 0xF8) == 0xF0) {
            if (_c > 0xF4 || _i + 3 >= _len) {
                return false;
            }
            var _c1 = buffer_peek(_buf, _pos + _i + 1, buffer_u8);
            var _c2 = buffer_peek(_buf, _pos + _i + 2, buffer_u8);
            var _c3 = buffer_peek(_buf, _pos + _i + 3, buffer_u8);
            if ((_c1 & 0xC0) != 0x80 || (_c2 & 0xC0) != 0x80 || (_c3 & 0xC0) != 0x80) {
                return false;
            }
            if (_c == 0xF0 && _c1 < 0x90) {
                return false;
            }
            if (_c == 0xF4 && _c1 >= 0x90) {
                return false;
            }
            _i += 4;
        } else {
            return false;
        }
    }
    return true;
}

/// @function omnibuf_is_valid_map_key_wt(_wt)
/// @param {Real} _wt
/// @return {Bool}
function omnibuf_is_valid_map_key_wt(_wt) {
    switch (_wt) {
        case OMNIBUF_WIRE_UINT:
        case OMNIBUF_WIRE_SINT:
        case OMNIBUF_WIRE_BOOL_FALSE:
        case OMNIBUF_WIRE_FIXED32:
        case OMNIBUF_WIRE_FIXED64:
        case OMNIBUF_WIRE_SFIXED32:
        case OMNIBUF_WIRE_SFIXED64:
        case OMNIBUF_WIRE_STRING:
            return true;
        default:
            return false;
    }
}

/// @function omnibuf_is_valid_map_val_wt(_wt)
/// @param {Real} _wt
/// @return {Bool}
function omnibuf_is_valid_map_val_wt(_wt) {
    return (_wt >= 0 && _wt <= OMNIBUF_WIRE_EXTENDED && _wt != OMNIBUF_WIRE_BOOL_TRUE);
}

/// @function omnibuf_read_utf8_string(_buf, _pos, _len)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _len
/// @return {String}
function omnibuf_read_utf8_string(_buf, _pos, _len) {
    if (_len <= 0) {
        return "";
    }
    var _tmp = buffer_create(_len + 1, buffer_fixed, 1);
    buffer_copy(_buf, _pos, _len, _tmp, 0);
    buffer_poke(_tmp, _len, buffer_u8, 0);
    buffer_seek(_tmp, buffer_seek_start, 0);
    var _str = buffer_read(_tmp, buffer_string);
    buffer_delete(_tmp);
    return _str;
}

/// @description Strict OmniBuf v1 DRAFT-1 decoder and validator (MaxNestingDepth=32, canonical bools, WireExtended, trailing bytes).

/// @function omnibuf_parse_array_header(_buf, _pos, _end)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _end
/// @return {Struct}
function omnibuf_parse_array_header(_buf, _pos, _end) {
    var _body_len = _end - _pos;
    if (_body_len < 2) {
        return omnibuf_err("omnibuf: WireArray body shorter than 2 bytes");
    }
    var _elem_wt = buffer_peek(_buf, _pos, buffer_u8);
    if (_elem_wt > OMNIBUF_WIRE_EXTENDED || _elem_wt == OMNIBUF_WIRE_BOOL_TRUE) {
        return omnibuf_err("omnibuf: invalid WireArray element wire type");
    }
    var _cnt_res = omnibuf_read_varint(_buf, _pos + 1, _end);
    if (!_cnt_res.ok) {
        return _cnt_res;
    }
    if (_cnt_res.value.value < int64(0)) {
        return omnibuf_err("omnibuf: negative WireArray count");
    }
    var _count = real(_cnt_res.value.value);
    if (_count < 0) {
        return omnibuf_err("omnibuf: negative WireArray count");
    }
    var _data_pos = _cnt_res.value.next_pos;
    var _rem = _end - _data_pos;

    var _width = 0;
    if (_elem_wt == OMNIBUF_WIRE_BOOL_FALSE) {
        _width = 1;
    } else if (_elem_wt == OMNIBUF_WIRE_FIXED32 || _elem_wt == OMNIBUF_WIRE_SFIXED32 || _elem_wt == OMNIBUF_WIRE_FLOAT32) {
        _width = 4;
    } else if (_elem_wt == OMNIBUF_WIRE_FIXED64 || _elem_wt == OMNIBUF_WIRE_SFIXED64 || _elem_wt == OMNIBUF_WIRE_FLOAT64) {
        _width = 8;
    }

    if (_width > 0) {
        if ((_rem mod _width) != 0 || _count != (_rem div _width)) {
            return omnibuf_err("omnibuf: fixed-width WireArray length mismatch");
        }
    } else {
        if ((_count == 0 && _rem != 0) || _count > _rem) {
            return omnibuf_err("omnibuf: WireArray count exceeds remaining bytes");
        }
    }
    return omnibuf_ok({
        elem_wt: _elem_wt,
        count: _count,
        data_pos: _data_pos
    });
}

/// @function omnibuf_parse_map_header(_buf, _pos, _end)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _end
/// @return {Struct}
function omnibuf_parse_map_header(_buf, _pos, _end) {
    var _body_len = _end - _pos;
    if (_body_len < 3) {
        return omnibuf_err("omnibuf: WireMap body shorter than 3 bytes");
    }
    var _key_wt = buffer_peek(_buf, _pos, buffer_u8);
    var _val_wt = buffer_peek(_buf, _pos + 1, buffer_u8);
    if (!omnibuf_is_valid_map_key_wt(_key_wt) || !omnibuf_is_valid_map_val_wt(_val_wt)) {
        return omnibuf_err("omnibuf: invalid WireMap key/value wire type");
    }
    var _cnt_res = omnibuf_read_varint(_buf, _pos + 2, _end);
    if (!_cnt_res.ok) {
        return _cnt_res;
    }
    if (_cnt_res.value.value < int64(0)) {
        return omnibuf_err("omnibuf: negative WireMap count");
    }
    var _count = real(_cnt_res.value.value);
    if (_count < 0) {
        return omnibuf_err("omnibuf: negative WireMap count");
    }
    var _data_pos = _cnt_res.value.next_pos;
    var _rem = _end - _data_pos;
    if ((_count == 0 && _rem != 0) || _count > (_rem div 2)) {
        return omnibuf_err("omnibuf: WireMap count exceeds remaining bytes");
    }
    return omnibuf_ok({
        key_wt: _key_wt,
        val_wt: _val_wt,
        count: _count,
        data_pos: _data_pos
    });
}

/// @function omnibuf_skip_value_fast(_buf, _pos, _end, _wt)
/// @param {Id.Buffer} _buf
/// @param {Real} _pos
/// @param {Real} _end
/// @param {Real} _wt
/// @return {Struct}
function omnibuf_skip_value_fast(_buf, _pos, _end, _wt) {
    switch (_wt) {
        case OMNIBUF_WIRE_UINT:
        case OMNIBUF_WIRE_SINT: {
            if (_pos >= _end) {
                return omnibuf_err("omnibuf: truncated varint");
            }
            var _vb0 = buffer_peek(_buf, _pos, buffer_u8);
            if ((_vb0 & 1) != 0) {
                return omnibuf_ok(_pos + 1);
            }
            if ((_vb0 & 2) != 0) {
                return (_pos + 2 <= _end) ? omnibuf_ok(_pos + 2) : omnibuf_err("omnibuf: truncated 2-byte varint");
            }
            if ((_vb0 & 4) != 0) {
                return (_pos + 4 <= _end) ? omnibuf_ok(_pos + 4) : omnibuf_err("omnibuf: truncated 4-byte varint");
            }
            if (_vb0 == 0) {
                return (_pos + 9 <= _end) ? omnibuf_ok(_pos + 9) : omnibuf_err("omnibuf: truncated 9-byte varint");
            }
            return omnibuf_err("omnibuf: reserved varint prefix");
        }
        case OMNIBUF_WIRE_BOOL_FALSE:
        case OMNIBUF_WIRE_BOOL_TRUE:
            return omnibuf_ok(_pos);
        case OMNIBUF_WIRE_FIXED32:
        case OMNIBUF_WIRE_SFIXED32:
        case OMNIBUF_WIRE_FLOAT32:
            if (_pos + 4 > _end) {
                return omnibuf_err("omnibuf: truncated 32-bit field");
            }
            return omnibuf_ok(_pos + 4);
        case OMNIBUF_WIRE_FIXED64:
        case OMNIBUF_WIRE_SFIXED64:
        case OMNIBUF_WIRE_FLOAT64:
            if (_pos + 8 > _end) {
                return omnibuf_err("omnibuf: truncated 64-bit field");
            }
            return omnibuf_ok(_pos + 8);
        case OMNIBUF_WIRE_STRING:
        case OMNIBUF_WIRE_BYTES:
        case OMNIBUF_WIRE_SUBMSG:
        case OMNIBUF_WIRE_ARRAY:
        case OMNIBUF_WIRE_MAP:
        case OMNIBUF_WIRE_EXTENDED: {
            var _lr = omnibuf_read_varint(_buf, _pos, _end);
            if (!_lr.ok) {
                return _lr;
            }
            if (_lr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative length-delimited field length");
            }
            var _blen = real(_lr.value.value);
            var _start = _lr.value.next_pos;
            if (_blen < 0) {
                return omnibuf_err("omnibuf: negative length-delimited field length");
            }
            if (_wt == OMNIBUF_WIRE_EXTENDED && _blen < 1) {
                return omnibuf_err("omnibuf: WireExtended missing 1-byte subtype ID");
            }
            if (_start + _blen > _end) {
                return omnibuf_err("omnibuf: length-delimited field exceeds packet bounds");
            }
            if (_wt == OMNIBUF_WIRE_ARRAY) {
                var _ah = omnibuf_parse_array_header(_buf, _start, _start + _blen);
                if (!_ah.ok) {
                    return _ah;
                }
            } else if (_wt == OMNIBUF_WIRE_MAP) {
                var _mh = omnibuf_parse_map_header(_buf, _start, _start + _blen);
                if (!_mh.ok) {
                    return _mh;
                }
            }
            return omnibuf_ok(_start + _blen);
        }
        default:
            return omnibuf_err("omnibuf: unsupported wire type");
    }
}

/// @function omnibuf_validate_container_entry(_buf, _pos, _end, _wt, _depth)
function omnibuf_validate_container_entry(_buf, _pos, _end, _wt, _depth) {
    if (_wt == OMNIBUF_WIRE_BOOL_FALSE) {
        if (_pos >= _end) {
            return omnibuf_err("omnibuf: truncated container bool");
        }
        var _b = buffer_peek(_buf, _pos, buffer_u8);
        if (_b > 1) {
            return omnibuf_err("omnibuf: non-canonical bool byte in container");
        }
        return omnibuf_ok(_pos + 1);
    }
    return omnibuf_validate_value(_buf, _pos, _end, _wt, _depth);
}

/// @function omnibuf_validate_field0_body(_buf, _pos, _end, _depth)
function omnibuf_validate_field0_body(_buf, _pos, _end, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: Field #0 SchemaMeta exceeds MaxNestingDepth");
    }
    var _p = _pos;
    while (_p < _end) {
        var _tr = omnibuf_read_varint(_buf, _p, _end);
        if (!_tr.ok) {
            return _tr;
        }
        var _tag = _tr.value.value;
        if (_tag < int64(0)) {
            return omnibuf_err("omnibuf: invalid field tag inside Field #0 SchemaMeta");
        }
        var _fnum = real(_tag >> int64(4));
        var _wt = real(_tag & int64(0x0F));
        _p = _tr.value.next_pos;
        if (_fnum <= 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
            return omnibuf_err("omnibuf: invalid field number inside Field #0 SchemaMeta");
        }
        if (_fnum == 1) {
            if (_wt != OMNIBUF_WIRE_STRING) {
                return omnibuf_err("omnibuf: SchemaMeta type_name must be WireString");
            }
            var _sr = omnibuf_read_varint(_buf, _p, _end);
            if (!_sr.ok) {
                return _sr;
            }
            if (_sr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative SchemaMeta type_name length");
            }
            var _slen = real(_sr.value.value);
            _p = _sr.value.next_pos;
            if (_slen < 0 || _p + _slen > _end || !omnibuf_is_valid_utf8(_buf, _p, _slen)) {
                return omnibuf_err("omnibuf: invalid UTF-8 in SchemaMeta type_name");
            }
            _p += _slen;
        } else if (_fnum == 2 || _fnum == 3) {
            if (_wt != OMNIBUF_WIRE_MAP) {
                return omnibuf_err("omnibuf: SchemaMeta map field must be WireMap");
            }
            if (_depth + 1 > OMNIBUF_MAX_NESTING_DEPTH) {
                return omnibuf_err("omnibuf: SchemaMeta map exceeds MaxNestingDepth");
            }
            var _mr = omnibuf_read_varint(_buf, _p, _end);
            if (!_mr.ok) {
                return _mr;
            }
            if (_mr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative SchemaMeta map length");
            }
            var _mlen = real(_mr.value.value);
            var _mstart = _mr.value.next_pos;
            var _mend = _mstart + _mlen;
            if (_mlen < 0 || _mend > _end) {
                return omnibuf_err("omnibuf: truncated SchemaMeta map");
            }
            var _mh = omnibuf_parse_map_header(_buf, _mstart, _mend);
            if (!_mh.ok) {
                return _mh;
            }
            var _exp_vwt = (_fnum == 2) ? OMNIBUF_WIRE_STRING : OMNIBUF_WIRE_SUBMSG;
            if (_mh.value.key_wt != OMNIBUF_WIRE_UINT || _mh.value.val_wt != _exp_vwt) {
                return omnibuf_err("omnibuf: invalid SchemaMeta map types");
            }
            var _mp = _mh.value.data_pos;
            for (var _i = 0; _i < _mh.value.count; _i++) {
                var _kr = omnibuf_read_varint(_buf, _mp, _mend);
                if (!_kr.ok) {
                    return _kr;
                }
                if (_kr.value.value <= int64(0)) {
                    return omnibuf_err("omnibuf: SchemaMeta key out of field number range");
                }
                var _knum = real(_kr.value.value);
                if (_knum <= 0 || _knum > OMNIBUF_MAX_FIELD_NUM) {
                    return omnibuf_err("omnibuf: SchemaMeta key out of field number range");
                }
                _mp = _kr.value.next_pos;
                var _vr = omnibuf_read_varint(_buf, _mp, _mend);
                if (!_vr.ok) {
                    return _vr;
                }
                if (_vr.value.value < int64(0)) {
                    return omnibuf_err("omnibuf: negative SchemaMeta map value length");
                }
                var _vlen = real(_vr.value.value);
                var _vstart = _vr.value.next_pos;
                if (_vlen < 0 || _vstart + _vlen > _mend) {
                    return omnibuf_err("omnibuf: truncated SchemaMeta map value");
                }
                if (_fnum == 2) {
                    if (!omnibuf_is_valid_utf8(_buf, _vstart, _vlen)) {
                        return omnibuf_err("omnibuf: invalid UTF-8 in SchemaMeta field name");
                    }
                } else {
                    var _cr = omnibuf_validate_field0_body(_buf, _vstart, _vstart + _vlen, _depth + 2);
                    if (!_cr.ok) {
                        return _cr;
                    }
                }
                _mp = _vstart + _vlen;
            }
            if (_mp != _mend) {
                return omnibuf_err("omnibuf: trailing bytes in SchemaMeta map");
            }
            _p = _mend;
        } else {
            var _vr = omnibuf_validate_value(_buf, _p, _end, _wt, _depth);
            if (!_vr.ok) {
                return _vr;
            }
            _p = _vr.value;
        }
    }
    return omnibuf_ok(true);
}

/// @function omnibuf_validate_value(_buf, _pos, _end, _wt, _depth)
function omnibuf_validate_value(_buf, _pos, _end, _wt, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: nesting depth exceeds MaxNestingDepth");
    }
    if (_wt == OMNIBUF_WIRE_STRING) {
        var _sr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_sr.ok) {
            return _sr;
        }
        if (_sr.value.value < int64(0)) {
            return omnibuf_err("omnibuf: negative WireString length");
        }
        var _slen = real(_sr.value.value);
        var _sstart = _sr.value.next_pos;
        if (_slen < 0 || _sstart + _slen > _end) {
            return omnibuf_err("omnibuf: truncated WireString");
        }
        if (!omnibuf_is_valid_utf8(_buf, _sstart, _slen)) {
            return omnibuf_err("omnibuf: invalid UTF-8 in WireString");
        }
        return omnibuf_ok(_sstart + _slen);
    }
    if (_wt == OMNIBUF_WIRE_SUBMSG) {
        var _lr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_lr.ok) {
            return _lr;
        }
        if (_lr.value.value < int64(0)) {
            return omnibuf_err("omnibuf: negative WireSubMsg length");
        }
        var _blen = real(_lr.value.value);
        var _bstart = _lr.value.next_pos;
        if (_blen < 0 || _bstart + _blen > _end) {
            return omnibuf_err("omnibuf: truncated WireSubMsg");
        }
        var _sub_res = omnibuf_validate_message(_buf, _bstart, _bstart + _blen, _depth + 1);
        if (!_sub_res.ok) {
            return _sub_res;
        }
        return omnibuf_ok(_bstart + _blen);
    }
    if (_wt == OMNIBUF_WIRE_ARRAY) {
        if (_depth + 1 > OMNIBUF_MAX_NESTING_DEPTH) {
            return omnibuf_err("omnibuf: WireArray exceeds MaxNestingDepth");
        }
        var _lr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_lr.ok) {
            return _lr;
        }
        if (_lr.value.value < int64(0)) {
            return omnibuf_err("omnibuf: negative WireArray length");
        }
        var _blen = real(_lr.value.value);
        var _bstart = _lr.value.next_pos;
        var _bend = _bstart + _blen;
        if (_blen < 0 || _bend > _end) {
            return omnibuf_err("omnibuf: truncated WireArray");
        }
        var _ah = omnibuf_parse_array_header(_buf, _bstart, _bend);
        if (!_ah.ok) {
            return _ah;
        }
        var _p = _ah.value.data_pos;
        for (var _i = 0; _i < _ah.value.count; _i++) {
            var _er = omnibuf_validate_container_entry(_buf, _p, _bend, _ah.value.elem_wt, _depth + 1);
            if (!_er.ok) {
                return _er;
            }
            _p = _er.value;
        }
        if (_p != _bend) {
            return omnibuf_err("omnibuf: trailing bytes in WireArray");
        }
        return omnibuf_ok(_bend);
    }
    if (_wt == OMNIBUF_WIRE_MAP) {
        if (_depth + 1 > OMNIBUF_MAX_NESTING_DEPTH) {
            return omnibuf_err("omnibuf: WireMap exceeds MaxNestingDepth");
        }
        var _lr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_lr.ok) {
            return _lr;
        }
        if (_lr.value.value < int64(0)) {
            return omnibuf_err("omnibuf: negative WireMap length");
        }
        var _blen = real(_lr.value.value);
        var _bstart = _lr.value.next_pos;
        var _bend = _bstart + _blen;
        if (_blen < 0 || _bend > _end) {
            return omnibuf_err("omnibuf: truncated WireMap");
        }
        var _mh = omnibuf_parse_map_header(_buf, _bstart, _bend);
        if (!_mh.ok) {
            return _mh;
        }
        var _p = _mh.value.data_pos;
        for (var _i = 0; _i < _mh.value.count; _i++) {
            var _kr = omnibuf_validate_container_entry(_buf, _p, _bend, _mh.value.key_wt, _depth + 1);
            if (!_kr.ok) {
                return _kr;
            }
            var _vr = omnibuf_validate_container_entry(_buf, _kr.value, _bend, _mh.value.val_wt, _depth + 1);
            if (!_vr.ok) {
                return _vr;
            }
            _p = _vr.value;
        }
        if (_p != _bend) {
            return omnibuf_err("omnibuf: trailing bytes in WireMap");
        }
        return omnibuf_ok(_bend);
    }
    if (_wt == OMNIBUF_WIRE_EXTENDED) {
        var _lr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_lr.ok) {
            return _lr;
        }
        if (_lr.value.value < int64(0)) {
            return omnibuf_err("omnibuf: invalid WireExtended payload length");
        }
        var _blen = real(_lr.value.value);
        var _bstart = _lr.value.next_pos;
        if (_blen < 1 || _bstart + _blen > _end) {
            return omnibuf_err("omnibuf: invalid WireExtended payload length");
        }
        return omnibuf_ok(_bstart + _blen);
    }
    return omnibuf_skip_value_fast(_buf, _pos, _end, _wt);
}

/// @function omnibuf_validate_message(_buf, _start, _end, _depth)
/// @param {Id.Buffer} _buf
/// @param {Real} [_start=0]
/// @param {Real} [_end=-1]
/// @param {Real} [_depth=0]
/// @return {Struct}
function omnibuf_validate_message(_buf, _start = 0, _end = -1, _depth = 0) {
    var _limit = (_end < 0) ? buffer_get_size(_buf) : _end;
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: message nesting depth exceeds MaxNestingDepth");
    }
    var _pos = _start;
    while (_pos < _limit) {
        var _tr = omnibuf_read_varint(_buf, _pos, _limit);
        if (!_tr.ok) {
            return _tr;
        }
        var _tag = _tr.value.value;
        if (_tag < int64(0)) {
            return omnibuf_err("omnibuf: invalid negative field tag");
        }
        var _fnum = real(_tag >> int64(4));
        var _wt = real(_tag & int64(0x0F));
        _pos = _tr.value.next_pos;
        if (_fnum < 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
            return omnibuf_err("omnibuf: field number exceeds maximum");
        }
        if (_fnum == 0) {
            if (_wt != OMNIBUF_WIRE_SUBMSG) {
                return omnibuf_err("omnibuf: Field #0 must have WireSubMsg wire type");
            }
            var _f0r = omnibuf_read_varint(_buf, _pos, _limit);
            if (!_f0r.ok) {
                return _f0r;
            }
            if (_f0r.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative Field #0 SchemaMeta length");
            }
            var _f0len = real(_f0r.value.value);
            var _f0start = _f0r.value.next_pos;
            if (_f0len < 0 || _f0start + _f0len > _limit) {
                return omnibuf_err("omnibuf: truncated Field #0 SchemaMeta");
            }
            var _v0 = omnibuf_validate_field0_body(_buf, _f0start, _f0start + _f0len, _depth + 1);
            if (!_v0.ok) {
                return _v0;
            }
            _pos = _f0start + _f0len;
        } else {
            var _vr = omnibuf_validate_value(_buf, _pos, _limit, _wt, _depth);
            if (!_vr.ok) {
                return _vr;
            }
            _pos = _vr.value;
        }
    }
    return omnibuf_ok(true);
}

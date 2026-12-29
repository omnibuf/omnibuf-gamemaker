/// @description Schema-less OmniBuf blind decoder and JSON bridge with preliminary Field #0 scan.

/// @function omnibuf_decode_schema_meta(_buf, _start, _end, _depth)
/// @return {Struct} Result containing { type_name, fields, children }
function omnibuf_decode_schema_meta(_buf, _start, _end, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: SchemaMeta depth exceeded");
    }
    var _meta = {
        type_name: "",
        fields: {},
        children: {}
    };
    var _p = _start;
    while (_p < _end) {
        var _tr = omnibuf_read_varint(_buf, _p, _end);
        if (!_tr.ok) {
            return _tr;
        }
        var _tag = _tr.value.value;
        if (_tag < int64(0)) {
            return omnibuf_err("omnibuf: invalid field inside SchemaMeta");
        }
        var _fnum = real(_tag >> int64(4));
        var _wt = real(_tag & int64(0x0F));
        _p = _tr.value.next_pos;
        if (_fnum <= 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
            return omnibuf_err("omnibuf: invalid field inside SchemaMeta");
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
            _meta.type_name = omnibuf_read_utf8_string(_buf, _p, _slen);
            _p += _slen;
        } else if (_fnum == 2 || _fnum == 3) {
            if (_wt != OMNIBUF_WIRE_MAP) {
                return omnibuf_err("omnibuf: SchemaMeta map must be WireMap");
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
                return omnibuf_err("omnibuf: invalid SchemaMeta map wire types");
            }
            var _mp = _mh.value.data_pos;
            for (var _i = 0; _i < _mh.value.count; _i++) {
                var _kr = omnibuf_read_varint(_buf, _mp, _mend);
                if (!_kr.ok) {
                    return _kr;
                }
                if (_kr.value.value <= int64(0)) {
                    return omnibuf_err("omnibuf: SchemaMeta field number out of range");
                }
                var _knum = real(_kr.value.value);
                if (_knum <= 0 || _knum > OMNIBUF_MAX_FIELD_NUM) {
                    return omnibuf_err("omnibuf: SchemaMeta field number out of range");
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
                var _kstr = string(_knum);
                if (_fnum == 2) {
                    if (!omnibuf_is_valid_utf8(_buf, _vstart, _vlen)) {
                        return omnibuf_err("omnibuf: invalid UTF-8 in SchemaMeta field name");
                    }
                    struct_set(_meta.fields, _kstr, omnibuf_read_utf8_string(_buf, _vstart, _vlen));
                } else {
                    var _cr = omnibuf_decode_schema_meta(_buf, _vstart, _vstart + _vlen, _depth + 2);
                    if (!_cr.ok) {
                        return _cr;
                    }
                    struct_set(_meta.children, _kstr, _cr.value);
                }
                _mp = _vstart + _vlen;
            }
            if (_mp != _mend) {
                return omnibuf_err("omnibuf: trailing bytes in SchemaMeta map");
            }
            _p = _mend;
        } else {
            var _skip = omnibuf_validate_value(_buf, _p, _end, _wt, _depth);
            if (!_skip.ok) {
                return _skip;
            }
            _p = _skip.value;
        }
    }
    return omnibuf_ok(_meta);
}

/// @function omnibuf_merge_schema_meta(_dst, _src)
function omnibuf_merge_schema_meta(_dst, _src) {
    if (is_undefined(_dst)) {
        return _src;
    }
    if (is_undefined(_src)) {
        return _dst;
    }
    if (_src.type_name != "") {
        _dst.type_name = _src.type_name;
    }
    var _fkeys = struct_get_names(_src.fields);
    for (var _i = 0; _i < array_length(_fkeys); _i++) {
        var _k = _fkeys[_i];
        struct_set(_dst.fields, _k, struct_get(_src.fields, _k));
    }
    var _ckeys = struct_get_names(_src.children);
    for (var _i = 0; _i < array_length(_ckeys); _i++) {
        var _ck = _ckeys[_i];
        var _sc = struct_get(_src.children, _ck);
        if (struct_exists(_dst.children, _ck)) {
            struct_set(_dst.children, _ck, omnibuf_merge_schema_meta(struct_get(_dst.children, _ck), _sc));
        } else {
            struct_set(_dst.children, _ck, _sc);
        }
    }
    return _dst;
}

/// @function omnibuf_decode_blind_container_val(_buf, _pos, _end, _wt, _child_meta, _depth)
function omnibuf_decode_blind_container_val(_buf, _pos, _end, _wt, _child_meta, _depth) {
    switch (_wt) {
        case OMNIBUF_WIRE_UINT: {
            var _r = omnibuf_read_varint(_buf, _pos, _end);
            if (!_r.ok) {
                return _r;
            }
            return omnibuf_ok({ value: _r.value.value, next_pos: _r.value.next_pos });
        }
        case OMNIBUF_WIRE_SINT: {
            var _r = omnibuf_read_varint(_buf, _pos, _end);
            if (!_r.ok) {
                return _r;
            }
            return omnibuf_ok({ value: omnibuf_zigzag_decode(_r.value.value), next_pos: _r.value.next_pos });
        }
        case OMNIBUF_WIRE_BOOL_FALSE: {
            if (_pos >= _end) {
                return omnibuf_err("omnibuf: truncated bool container value");
            }
            var _b = buffer_peek(_buf, _pos, buffer_u8);
            if (_b > 1) {
                return omnibuf_err("omnibuf: non-canonical bool byte in container");
            }
            return omnibuf_ok({ value: (_b == 1), next_pos: _pos + 1 });
        }
        case OMNIBUF_WIRE_FIXED32:
            if (_pos + 4 > _end) {
                return omnibuf_err("omnibuf: truncated fixed32");
            }
            return omnibuf_ok({ value: buffer_peek(_buf, _pos, buffer_u32), next_pos: _pos + 4 });
        case OMNIBUF_WIRE_SFIXED32:
            if (_pos + 4 > _end) {
                return omnibuf_err("omnibuf: truncated sfixed32");
            }
            return omnibuf_ok({ value: buffer_peek(_buf, _pos, buffer_s32), next_pos: _pos + 4 });
        case OMNIBUF_WIRE_FLOAT32:
            if (_pos + 4 > _end) {
                return omnibuf_err("omnibuf: truncated float32");
            }
            return omnibuf_ok({ value: buffer_peek(_buf, _pos, buffer_f32), next_pos: _pos + 4 });
        case OMNIBUF_WIRE_FIXED64:
        case OMNIBUF_WIRE_SFIXED64:
            if (_pos + 8 > _end) {
                return omnibuf_err("omnibuf: truncated 64-bit fixed value");
            }
            return omnibuf_ok({ value: buffer_peek(_buf, _pos, buffer_u64), next_pos: _pos + 8 });
        case OMNIBUF_WIRE_FLOAT64:
            if (_pos + 8 > _end) {
                return omnibuf_err("omnibuf: truncated float64");
            }
            return omnibuf_ok({ value: buffer_peek(_buf, _pos, buffer_f64), next_pos: _pos + 8 });
        case OMNIBUF_WIRE_STRING: {
            var _sr = omnibuf_read_varint(_buf, _pos, _end);
            if (!_sr.ok) {
                return _sr;
            }
            if (_sr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative WireString length in container");
            }
            var _slen = real(_sr.value.value);
            var _sstart = _sr.value.next_pos;
            if (_slen < 0 || _sstart + _slen > _end || !omnibuf_is_valid_utf8(_buf, _sstart, _slen)) {
                return omnibuf_err("omnibuf: invalid WireString in container");
            }
            return omnibuf_ok({
                value: omnibuf_read_utf8_string(_buf, _sstart, _slen),
                next_pos: _sstart + _slen
            });
        }
        case OMNIBUF_WIRE_BYTES: {
            var _br = omnibuf_read_varint(_buf, _pos, _end);
            if (!_br.ok) {
                return _br;
            }
            if (_br.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative WireBytes length in container");
            }
            var _blen = real(_br.value.value);
            var _bstart = _br.value.next_pos;
            if (_blen < 0 || _bstart + _blen > _end) {
                return omnibuf_err("omnibuf: truncated WireBytes in container");
            }
            var _b64 = (_blen == 0) ? "" : buffer_base64_encode(_buf, _bstart, _blen);
            return omnibuf_ok({ value: _b64, next_pos: _bstart + _blen });
        }
        case OMNIBUF_WIRE_SUBMSG: {
            var _mr = omnibuf_read_varint(_buf, _pos, _end);
            if (!_mr.ok) {
                return _mr;
            }
            if (_mr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative WireSubMsg length in container");
            }
            var _mlen = real(_mr.value.value);
            var _mstart = _mr.value.next_pos;
            if (_mlen < 0 || _mstart + _mlen > _end) {
                return omnibuf_err("omnibuf: truncated WireSubMsg in container");
            }
            var _sub = omnibuf_decode_blind_slice(_buf, _mstart, _mstart + _mlen, _child_meta, _depth + 1);
            if (!_sub.ok) {
                return _sub;
            }
            return omnibuf_ok({ value: _sub.value, next_pos: _mstart + _mlen });
        }
        case OMNIBUF_WIRE_ARRAY: {
            var _ar = omnibuf_read_varint(_buf, _pos, _end);
            if (!_ar.ok) {
                return _ar;
            }
            if (_ar.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative nested WireArray length");
            }
            var _alen = real(_ar.value.value);
            var _astart = _ar.value.next_pos;
            if (_alen < 0 || _astart + _alen > _end) {
                return omnibuf_err("omnibuf: truncated nested WireArray");
            }
            var _arr = omnibuf_decode_blind_array(_buf, _astart, _astart + _alen, _child_meta, _depth + 1);
            if (!_arr.ok) {
                return _arr;
            }
            return omnibuf_ok({ value: _arr.value, next_pos: _astart + _alen });
        }
        case OMNIBUF_WIRE_MAP: {
            var _mr = omnibuf_read_varint(_buf, _pos, _end);
            if (!_mr.ok) {
                return _mr;
            }
            if (_mr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative nested WireMap length");
            }
            var _mlen = real(_mr.value.value);
            var _mstart = _mr.value.next_pos;
            if (_mlen < 0 || _mstart + _mlen > _end) {
                return omnibuf_err("omnibuf: truncated nested WireMap");
            }
            var _mp = omnibuf_decode_blind_map(_buf, _mstart, _mstart + _mlen, _child_meta, _depth + 1);
            if (!_mp.ok) {
                return _mp;
            }
            return omnibuf_ok({ value: _mp.value, next_pos: _mstart + _mlen });
        }
        default:
            return omnibuf_err("omnibuf: unrecognized wire type in blind container");
    }
}

/// @function omnibuf_decode_blind_array(_buf, _start, _end, _child_meta, _depth)
function omnibuf_decode_blind_array(_buf, _start, _end, _child_meta, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: WireArray exceeds MaxNestingDepth");
    }
    var _ah = omnibuf_parse_array_header(_buf, _start, _end);
    if (!_ah.ok) {
        return _ah;
    }
    var _out = [];
    var _p = _ah.value.data_pos;
    if (_ah.value.elem_wt == OMNIBUF_WIRE_EXTENDED) {
        if (_ah.value.count > 0) {
            return omnibuf_err("omnibuf: unrecognized WireExtended element in WireArray");
        }
        return (_p == _end) ? omnibuf_ok(_out) : omnibuf_err("omnibuf: WireArray trailing bytes");
    }
    for (var _i = 0; _i < _ah.value.count; _i++) {
        var _er = omnibuf_decode_blind_container_val(_buf, _p, _end, _ah.value.elem_wt, _child_meta, _depth);
        if (!_er.ok) {
            return _er;
        }
        array_push(_out, _er.value.value);
        _p = _er.value.next_pos;
    }
    if (_p != _end) {
        return omnibuf_err("omnibuf: WireArray trailing bytes");
    }
    return omnibuf_ok(_out);
}

/// @function omnibuf_decode_blind_map(_buf, _start, _end, _child_meta, _depth)
function omnibuf_decode_blind_map(_buf, _start, _end, _child_meta, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: WireMap exceeds MaxNestingDepth");
    }
    var _mh = omnibuf_parse_map_header(_buf, _start, _end);
    if (!_mh.ok) {
        return _mh;
    }
    var _out = {};
    var _p = _mh.value.data_pos;
    for (var _i = 0; _i < _mh.value.count; _i++) {
        var _kr = omnibuf_decode_blind_container_val(_buf, _p, _end, _mh.value.key_wt, undefined, _depth);
        if (!_kr.ok) {
            return _kr;
        }
        var _kstr = is_bool(_kr.value.value) ? (_kr.value.value ? "true" : "false") : string(_kr.value.value);
        var _vr = omnibuf_decode_blind_container_val(_buf, _kr.value.next_pos, _end, _mh.value.val_wt, _child_meta, _depth);
        if (!_vr.ok) {
            return _vr;
        }
        struct_set(_out, _kstr, _vr.value.value);
        _p = _vr.value.next_pos;
    }
    if (_p != _end) {
        return omnibuf_err("omnibuf: WireMap trailing bytes");
    }
    return omnibuf_ok(_out);
}

/// @function omnibuf_decode_blind_slice(_buf, _start, _end, _inherited_meta, _depth)
function omnibuf_decode_blind_slice(_buf, _start, _end, _inherited_meta, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return omnibuf_err("omnibuf: message nesting depth exceeds MaxNestingDepth");
    }
    /* Pass 1: Preliminary Field #0 scan so trailing SchemaMeta resolves earlier fields. */
    var _active_meta = _inherited_meta;
    var _scan = _start;
    while (_scan < _end) {
        var _tr = omnibuf_read_varint(_buf, _scan, _end);
        if (!_tr.ok) {
            return _tr;
        }
        var _tag = _tr.value.value;
        if (_tag < int64(0)) {
            return omnibuf_err("omnibuf: field number out of range");
        }
        var _fnum = real(_tag >> int64(4));
        var _wt = real(_tag & int64(0x0F));
        _scan = _tr.value.next_pos;
        if (_fnum < 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
            return omnibuf_err("omnibuf: field number out of range");
        }
        if (_fnum == 0) {
            if (_wt != OMNIBUF_WIRE_SUBMSG) {
                return omnibuf_err("omnibuf: Field #0 must be WireSubMsg");
            }
            var _f0r = omnibuf_read_varint(_buf, _scan, _end);
            if (!_f0r.ok) {
                return _f0r;
            }
            if (_f0r.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative Field #0 SchemaMeta length");
            }
            var _f0len = real(_f0r.value.value);
            var _f0start = _f0r.value.next_pos;
            if (_f0len < 0 || _f0start + _f0len > _end) {
                return omnibuf_err("omnibuf: truncated Field #0 SchemaMeta");
            }
            var _mr = omnibuf_decode_schema_meta(_buf, _f0start, _f0start + _f0len, _depth + 1);
            if (!_mr.ok) {
                return _mr;
            }
            _active_meta = omnibuf_merge_schema_meta(_active_meta, _mr.value);
            _scan = _f0start + _f0len;
        } else {
            var _skip = omnibuf_skip_value_fast(_buf, _scan, _end, _wt);
            if (!_skip.ok) {
                return _skip;
            }
            _scan = _skip.value;
        }
    }

    /* Pass 2: Decode fields using resolved names and enforce field shape consistency. */
    var _out = {};
    var _owners = {};
    var _shapes = {};
    var _pos = _start;

    while (_pos < _end) {
        var _tr = omnibuf_read_varint(_buf, _pos, _end);
        if (!_tr.ok) {
            return _tr;
        }
        var _tag = _tr.value.value;
        if (_tag < int64(0)) {
            return omnibuf_err("omnibuf: field number out of range");
        }
        var _fnum = real(_tag >> int64(4));
        var _wt = real(_tag & int64(0x0F));
        _pos = _tr.value.next_pos;
        if (_fnum < 0 || _fnum > OMNIBUF_MAX_FIELD_NUM) {
            return omnibuf_err("omnibuf: field number out of range");
        }

        if (_fnum == 0) {
            var _f0r = omnibuf_read_varint(_buf, _pos, _end);
            if (!_f0r.ok || _f0r.value.value < int64(0)) {
                return omnibuf_err("omnibuf: truncated Field #0 SchemaMeta");
            }
            var _f0len2 = real(_f0r.value.value);
            if (_f0len2 < 0 || _f0r.value.next_pos + _f0len2 > _end) {
                return omnibuf_err("omnibuf: truncated Field #0 SchemaMeta");
            }
            _pos = _f0r.value.next_pos + _f0len2;
            continue;
        }

        var _fstr = string(_fnum);
        var _name = "field_" + _fstr;
        var _child_meta = undefined;
        if (!is_undefined(_active_meta)) {
            if (struct_exists(_active_meta.fields, _fstr)) {
                var _mapped = struct_get(_active_meta.fields, _fstr);
                if (_mapped != "") {
                    _name = _mapped;
                }
            }
            if (struct_exists(_active_meta.children, _fstr)) {
                _child_meta = struct_get(_active_meta.children, _fstr);
            }
        }

        if (struct_exists(_owners, _name) && struct_get(_owners, _name) != _fnum) {
            return omnibuf_err("omnibuf: Field #0 name collision");
        }
        struct_set(_owners, _name, _fnum);

        var _norm_wt = (_wt == OMNIBUF_WIRE_BOOL_TRUE) ? OMNIBUF_WIRE_BOOL_FALSE : _wt;
        if (struct_exists(_shapes, _fstr) && struct_get(_shapes, _fstr) != _norm_wt) {
            return omnibuf_err("omnibuf: field changed wire type within message");
        }
        struct_set(_shapes, _fstr, _norm_wt);

        if (_wt == OMNIBUF_WIRE_BOOL_FALSE || _wt == OMNIBUF_WIRE_BOOL_TRUE) {
            struct_set(_out, _name, _wt == OMNIBUF_WIRE_BOOL_TRUE);
        } else if (_wt == OMNIBUF_WIRE_ARRAY) {
            var _ar = omnibuf_read_varint(_buf, _pos, _end);
            if (!_ar.ok) {
                return _ar;
            }
            if (_ar.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative WireArray length");
            }
            var _alen = real(_ar.value.value);
            var _astart = _ar.value.next_pos;
            if (_alen < 0 || _astart + _alen > _end) {
                return omnibuf_err("omnibuf: truncated WireArray");
            }
            var _dec = omnibuf_decode_blind_array(_buf, _astart, _astart + _alen, _child_meta, _depth + 1);
            if (!_dec.ok) {
                return _dec;
            }
            if (struct_exists(_out, _name) && is_array(struct_get(_out, _name))) {
                var _prev = struct_get(_out, _name);
                for (var _i = 0; _i < array_length(_dec.value); _i++) {
                    array_push(_prev, _dec.value[_i]);
                }
            } else {
                struct_set(_out, _name, _dec.value);
            }
            _pos = _astart + _alen;
        } else if (_wt == OMNIBUF_WIRE_MAP) {
            var _mr = omnibuf_read_varint(_buf, _pos, _end);
            if (!_mr.ok) {
                return _mr;
            }
            if (_mr.value.value < int64(0)) {
                return omnibuf_err("omnibuf: negative WireMap length");
            }
            var _mlen = real(_mr.value.value);
            var _mstart = _mr.value.next_pos;
            if (_mlen < 0 || _mstart + _mlen > _end) {
                return omnibuf_err("omnibuf: truncated WireMap");
            }
            var _dec = omnibuf_decode_blind_map(_buf, _mstart, _mstart + _mlen, _child_meta, _depth + 1);
            if (!_dec.ok) {
                return _dec;
            }
            if (struct_exists(_out, _name) && is_struct(struct_get(_out, _name))) {
                var _prev_m = struct_get(_out, _name);
                var _mkeys = struct_get_names(_dec.value);
                for (var _i = 0; _i < array_length(_mkeys); _i++) {
                    struct_set(_prev_m, _mkeys[_i], struct_get(_dec.value, _mkeys[_i]));
                }
            } else {
                struct_set(_out, _name, _dec.value);
            }
            _pos = _mstart + _mlen;
        } else {
            var _vr = omnibuf_decode_blind_container_val(_buf, _pos, _end, _wt, _child_meta, _depth);
            if (!_vr.ok) {
                return _vr;
            }
            struct_set(_out, _name, _vr.value.value);
            _pos = _vr.value.next_pos;
        }
    }
    return omnibuf_ok(_out);
}

/// @function omnibuf_decode_blind(_buf, _byte_len)
/// @param {Id.Buffer} _buf
/// @param {Real} [_byte_len=-1]
/// @return {Struct} Result struct with decoded GML struct in .value
function omnibuf_decode_blind(_buf, _byte_len = -1) {
    var _end = (_byte_len < 0) ? buffer_get_size(_buf) : _byte_len;
    return omnibuf_decode_blind_slice(_buf, 0, _end, undefined, 0);
}

/// @function omnibuf_decode_blind_json(_buf, _byte_len)
/// @param {Id.Buffer} _buf
/// @param {Real} [_byte_len=-1]
/// @return {Struct} Result struct with JSON string in .value
function omnibuf_decode_blind_json(_buf, _byte_len = -1) {
    var _res = omnibuf_decode_blind(_buf, _byte_len);
    if (!_res.ok) {
        return _res;
    }
    return omnibuf_ok(json_stringify(_res.value));
}

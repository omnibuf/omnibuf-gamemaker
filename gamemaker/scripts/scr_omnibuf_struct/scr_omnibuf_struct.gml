/// @description Drop-in GML struct binary serialization over json_stringify / json_parse.

/// @function omnibuf_infer_array_elem_wt(_arr)
/// @param {Array} _arr
/// @return {Real}
function omnibuf_infer_array_elem_wt(_arr) {
    var _n = array_length(_arr);
    if (_n == 0) {
        return OMNIBUF_WIRE_UINT;
    }
    var _first = _arr[0];
    if (is_bool(_first)) {
        return OMNIBUF_WIRE_BOOL_FALSE;
    }
    if (is_string(_first)) {
        return OMNIBUF_WIRE_STRING;
    }
    if (is_struct(_first)) {
        return OMNIBUF_WIRE_SUBMSG;
    }
    if (is_array(_first)) {
        return OMNIBUF_WIRE_ARRAY;
    }
    var _has_float = false;
    var _has_neg = false;
    for (var _i = 0; _i < _n; _i++) {
        var _v = _arr[_i];
        if (is_real(_v) && frac(_v) != 0) {
            _has_float = true;
            break;
        }
        if (_v < 0) {
            _has_neg = true;
        }
    }
    if (_has_float) {
        return OMNIBUF_WIRE_FLOAT64;
    }
    return _has_neg ? OMNIBUF_WIRE_SINT : OMNIBUF_WIRE_UINT;
}

/// @function omnibuf_encode_array_body(_enc, _arr, _self_describing, _depth)
function omnibuf_encode_array_body(_enc, _arr, _self_describing, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        var _empty_lp = _enc.begin_container();
        buffer_write(_enc.buf, buffer_u8, OMNIBUF_WIRE_UINT);
        omnibuf_write_varint(_enc.buf, int64(0));
        _enc.end_container(_empty_lp);
        return;
    }
    var _elem_wt = omnibuf_infer_array_elem_wt(_arr);
    var _n = array_length(_arr);
    var _lp = _enc.begin_container();
    buffer_write(_enc.buf, buffer_u8, _elem_wt);
    omnibuf_write_varint(_enc.buf, int64(_n));

    for (var _i = 0; _i < _n; _i++) {
        var _v = _arr[_i];
        switch (_elem_wt) {
            case OMNIBUF_WIRE_BOOL_FALSE:
                buffer_write(_enc.buf, buffer_u8, _v ? 1 : 0);
                break;
            case OMNIBUF_WIRE_UINT:
                omnibuf_write_varint(_enc.buf, int64(_v));
                break;
            case OMNIBUF_WIRE_SINT:
                omnibuf_write_varint(_enc.buf, omnibuf_zigzag_encode(int64(_v)));
                break;
            case OMNIBUF_WIRE_FLOAT64:
                buffer_write(_enc.buf, buffer_f64, _v);
                break;
            case OMNIBUF_WIRE_STRING:
                _enc.write_string_payload(string(_v));
                break;
            case OMNIBUF_WIRE_SUBMSG: {
                var _sub_lp = _enc.begin_container();
                omnibuf_encode_struct_into(_enc, _v, _self_describing, _depth + 1);
                _enc.end_container(_sub_lp);
                break;
            }
            case OMNIBUF_WIRE_ARRAY:
                omnibuf_encode_array_body(_enc, _v, _self_describing, _depth + 1);
                break;
        }
    }
    _enc.end_container(_lp);
}

/// @function omnibuf_encode_struct_into(_enc, _struct, _self_describing, _depth)
function omnibuf_encode_struct_into(_enc, _struct, _self_describing, _depth) {
    if (_depth > OMNIBUF_MAX_NESTING_DEPTH) {
        return;
    }
    var _names = struct_get_names(_struct);
    array_sort(_names, true);
    var _count = array_length(_names);
    if (_count == 0) {
        return;
    }

    if (_self_describing) {
        var _entries = [];
        for (var _i = 0; _i < _count; _i++) {
            array_push(_entries, { num: _i + 1, name: _names[_i] });
        }
        _enc.write_field0_schema("", _entries);
    }

    for (var _i = 0; _i < _count; _i++) {
        var _fnum = _i + 1;
        var _val = struct_get(_struct, _names[_i]);
        if (is_undefined(_val)) {
            continue;
        }
        if (is_bool(_val)) {
            _enc.write_bool(_fnum, _val);
        } else if (is_string(_val)) {
            _enc.write_string(_fnum, _val);
        } else if (is_int64(_val) || is_int32(_val)) {
            if (_val < int64(0)) {
                _enc.write_sint(_fnum, _val);
            } else {
                _enc.write_uint(_fnum, _val);
            }
        } else if (is_real(_val)) {
            if (frac(_val) == 0 && _val >= -2147483648 && _val <= 2147483647) {
                if (_val < 0) {
                    _enc.write_sint(_fnum, int64(_val));
                } else {
                    _enc.write_uint(_fnum, int64(_val));
                }
            } else {
                _enc.write_f64(_fnum, _val);
            }
        } else if (is_array(_val)) {
            if (_depth + 1 > OMNIBUF_MAX_NESTING_DEPTH) {
                continue;
            }
            omnibuf_write_tag(_enc.buf, _fnum, OMNIBUF_WIRE_ARRAY);
            omnibuf_encode_array_body(_enc, _val, _self_describing, _depth + 1);
        } else if (is_struct(_val)) {
            if (_depth + 1 > OMNIBUF_MAX_NESTING_DEPTH) {
                continue;
            }
            omnibuf_write_tag(_enc.buf, _fnum, OMNIBUF_WIRE_SUBMSG);
            var _sub_lp = _enc.begin_container();
            omnibuf_encode_struct_into(_enc, _val, _self_describing, _depth + 1);
            _enc.end_container(_sub_lp);
        }
    }
}

/// @function omnibuf_encode_struct(_struct, _self_describing)
/// @description Drop-in binary replacement for json_stringify(). Encodes a GML struct into an OmniBuf buffer.
/// @param {Struct} _struct
/// @param {Bool} [_self_describing=true]
/// @return {Id.Buffer}
function omnibuf_encode_struct(_struct, _self_describing = true) {
    var _enc = new OmniBufEncoder(256);
    omnibuf_encode_struct_into(_enc, _struct, _self_describing, 0);
    var _out = _enc.finish_buffer();
    _enc.destroy();
    return _out;
}

/// @function omnibuf_decode_struct(_buf, _byte_len)
/// @description Drop-in binary replacement for json_parse(). Decodes an OmniBuf buffer into a GML struct.
/// @param {Id.Buffer} _buf
/// @param {Real} [_byte_len=-1]
/// @return {Struct|Undefined}
function omnibuf_decode_struct(_buf, _byte_len = -1) {
    var _res = omnibuf_decode_blind(_buf, _byte_len);
    if (!_res.ok) {
        return undefined;
    }
    return _res.value;
}

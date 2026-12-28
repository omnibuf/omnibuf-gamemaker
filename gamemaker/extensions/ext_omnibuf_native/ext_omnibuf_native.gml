/// @description High-level GML helpers wrapping the ext_omnibuf_native C99 FFI extension.

/// @function omnibuf_native_validate(_buf, _byte_len)
/// @param {Id.Buffer} _buf
/// @param {Real} [_byte_len=-1]
/// @return {Bool}
function omnibuf_native_validate(_buf, _byte_len = -1) {
    var _len = (_byte_len < 0) ? buffer_get_size(_buf) : _byte_len;
    return omnibuf_gm_validate(buffer_get_address(_buf), _len) == 1;
}

/// @function omnibuf_native_decode_blind(_buf, _byte_len)
/// @param {Id.Buffer} _buf
/// @param {Real} [_byte_len=-1]
/// @return {Struct}
function omnibuf_native_decode_blind(_buf, _byte_len = -1) {
    var _len = (_byte_len < 0) ? buffer_get_size(_buf) : _byte_len;
    var _json = omnibuf_gm_decode_blind_json(buffer_get_address(_buf), _len);
    if (_json == "") {
        var _err = omnibuf_gm_last_error();
        return omnibuf_err(_err != "" ? _err : "omnibuf: native decode failed");
    }
    return omnibuf_ok(json_parse(_json));
}

/// @function omnibuf_native_encode_struct(_struct, _self_describing)
/// @param {Struct} _struct
/// @param {Bool} [_self_describing=true]
/// @return {Struct} Result with buffer ID in .value
function omnibuf_native_encode_struct(_struct, _self_describing = true) {
    var _js = json_stringify(_struct);
    var _sd = _self_describing ? 1 : 0;
    var _cap = max(256, string_byte_length(_js));
    var _out = buffer_create(_cap, buffer_fixed, 1);
    var _res = omnibuf_gm_encode_blind_json(_js, buffer_get_address(_out), _cap, _sd);
    if (_res < 0) {
        var _need = -_res;
        if (_need > _cap) {
            buffer_resize(_out, _need);
            _res = omnibuf_gm_encode_blind_json(_js, buffer_get_address(_out), _need, _sd);
        }
    }
    if (_res < 0) {
        buffer_delete(_out);
        return omnibuf_err(omnibuf_gm_last_error());
    }
    buffer_resize(_out, max(1, _res));
    buffer_seek(_out, buffer_seek_start, 0);
    return omnibuf_ok(_out);
}

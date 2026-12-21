// URL and URLSearchParams of the WHATWG URL standard, for the pages of
// xploit_game_ui. The engine runs this before the first script of every page.
//
// Hosts are lowercased, and a host that is not ASCII is written in Punycode
// without the rest of the IDNA mapping. Everything else follows the standard.
(function (global) {
    'use strict';

    const SPECIAL = { ftp: 21, file: null, http: 80, https: 443, ws: 80, wss: 443 };
    const isSpecialScheme = (scheme) => Object.prototype.hasOwnProperty.call(SPECIAL, scheme);
    const REPLACEMENT = '\u{FFFD}';

    // ---- encoding --------------------------------------------------------------

    const toUSV = typeof String.prototype.toWellFormed === 'function'
        ? (value) => String(value).toWellFormed()
        : (value) => String(value).replace(/\p{Cs}/gu, REPLACEMENT);

    function utf8Bytes(codePoint) {
        if (codePoint < 0x80) return [codePoint];
        if (codePoint < 0x800) return [0xC0 | (codePoint >> 6), 0x80 | (codePoint & 63)];
        if (codePoint < 0x10000) return [0xE0 | (codePoint >> 12), 0x80 | ((codePoint >> 6) & 63), 0x80 | (codePoint & 63)];
        return [0xF0 | (codePoint >> 18), 0x80 | ((codePoint >> 12) & 63), 0x80 | ((codePoint >> 6) & 63), 0x80 | (codePoint & 63)];
    }

    function decodeUtf8(bytes) {
        let out = '';
        for (let i = 0; i < bytes.length;) {
            const b = bytes[i];
            let need = 0;
            let cp = 0;
            let min = 0;
            if (b < 0x80) { out += String.fromCharCode(b); i++; continue; }
            if (b >= 0xC2 && b <= 0xDF) { need = 1; cp = b & 31; min = 0x80; }
            else if (b >= 0xE0 && b <= 0xEF) { need = 2; cp = b & 15; min = 0x800; }
            else if (b >= 0xF0 && b <= 0xF4) { need = 3; cp = b & 7; min = 0x10000; }
            else { out += REPLACEMENT; i++; continue; }
            let j = 1;
            for (; j <= need; j++) {
                const next = bytes[i + j];
                if (next === undefined || (next & 0xC0) !== 0x80) break;
                cp = (cp << 6) | (next & 63);
            }
            if (j <= need || cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                out += REPLACEMENT;
                i += Math.max(1, j);
                continue;
            }
            out += String.fromCodePoint(cp);
            i += need + 1;
        }
        return out;
    }

    const HEX = '0123456789ABCDEF';
    const isHex = (c) => c !== undefined && /^[0-9A-Fa-f]$/.test(c);

    // The sets of the standard, as a test of one ASCII code point.
    const inC0 = (c) => c < 0x20 || c > 0x7E;
    const inFragment = (c) => inC0(c) || c === 0x20 || c === 0x22 || c === 0x3C || c === 0x3E || c === 0x60;
    const inQuery = (c) => inC0(c) || c === 0x20 || c === 0x22 || c === 0x23 || c === 0x3C || c === 0x3E;
    const inSpecialQuery = (c) => inQuery(c) || c === 0x27;
    const inPath = (c) => inQuery(c) || c === 0x3F || c === 0x60 || c === 0x7B || c === 0x7D;
    const inUserinfo = (c) => inPath(c) || c === 0x2F || c === 0x3A || c === 0x3B || c === 0x3D || c === 0x40 ||
        (c >= 0x5B && c <= 0x5E) || c === 0x7C;
    const inComponent = (c) => inUserinfo(c) || (c >= 0x24 && c <= 0x26) || c === 0x2B || c === 0x2C;
    const inForm = (c) => inComponent(c) || c === 0x21 || (c >= 0x27 && c <= 0x29) || c === 0x7E;

    function encode(text, inSet, spaceAsPlus) {
        let out = '';
        for (const ch of text) {
            const cp = ch.codePointAt(0);
            if (spaceAsPlus && cp === 0x20) { out += '+'; continue; }
            if (cp < 0x80 && !inSet(cp)) { out += ch; continue; }
            for (const byte of utf8Bytes(cp)) out += '%' + HEX[byte >> 4] + HEX[byte & 15];
        }
        return out;
    }

    function percentDecode(text) {
        const bytes = [];
        for (const ch of text) {
            for (const byte of utf8Bytes(ch.codePointAt(0))) bytes.push(byte);
        }
        const out = [];
        for (let i = 0; i < bytes.length; i++) {
            const b = bytes[i];
            if (b === 0x25 && i + 2 < bytes.length && isHex(String.fromCharCode(bytes[i + 1])) && isHex(String.fromCharCode(bytes[i + 2]))) {
                out.push(parseInt(String.fromCharCode(bytes[i + 1], bytes[i + 2]), 16));
                i += 2;
            } else {
                out.push(b);
            }
        }
        return out;
    }

    // ---- hosts -----------------------------------------------------------------

    const FORBIDDEN_HOST = /[\x00\t\n\r #/:<>?@[\\\]^|]/;
    const FORBIDDEN_DOMAIN = /[\x00-\x1F #%/:<>?@[\\\]^|\x7F]/;

    function parseIPv4Number(text) {
        if (text === '') return NaN;
        let radix = 10;
        if (text.length >= 2 && (text.startsWith('0x') || text.startsWith('0X'))) { text = text.slice(2); radix = 16; }
        else if (text.length >= 2 && text[0] === '0') { text = text.slice(1); radix = 8; }
        if (text === '') return 0;
        const valid = radix === 10 ? /^[0-9]+$/ : radix === 16 ? /^[0-9A-Fa-f]+$/ : /^[0-7]+$/;
        return valid.test(text) ? parseInt(text, radix) : NaN;
    }

    function endsInANumber(text) {
        const parts = text.split('.');
        if (parts[parts.length - 1] === '') {
            if (parts.length === 1) return false;
            parts.pop();
        }
        const last = parts[parts.length - 1];
        return /^[0-9]+$/.test(last) || !Number.isNaN(parseIPv4Number(last));
    }

    function parseIPv4(text) {
        const parts = text.split('.');
        if (parts[parts.length - 1] === '' && parts.length > 1) parts.pop();
        if (parts.length > 4) return null;
        const numbers = parts.map(parseIPv4Number);
        if (numbers.some((n) => Number.isNaN(n))) return null;
        for (let i = 0; i < numbers.length - 1; i++) if (numbers[i] > 255) return null;
        if (numbers[numbers.length - 1] >= 256 ** (5 - numbers.length)) return null;
        let address = numbers[numbers.length - 1];
        for (let i = 0; i < numbers.length - 1; i++) address += numbers[i] * 256 ** (3 - i);
        const out = [];
        for (let i = 0; i < 4; i++) { out.unshift(String(address % 256)); address = Math.floor(address / 256); }
        return out.join('.');
    }

    function parseIPv6(input) {
        const address = [0, 0, 0, 0, 0, 0, 0, 0];
        let piece = 0;
        let compress = null;
        let p = 0;
        const c = (i) => input[i];
        const digit = (i) => c(i) !== undefined && /[0-9]/.test(c(i));
        if (c(p) === ':') {
            if (c(p + 1) !== ':') return null;
            p += 2;
            compress = ++piece;
        }
        while (c(p) !== undefined) {
            if (piece === 8) return null;
            if (c(p) === ':') {
                if (compress !== null) return null;
                p++;
                compress = ++piece;
                continue;
            }
            let value = 0;
            let length = 0;
            while (length < 4 && isHex(c(p))) { value = value * 16 + parseInt(c(p), 16); p++; length++; }
            if (c(p) === '.') {
                if (length === 0) return null;
                p -= length;
                if (piece > 6) return null;
                let seen = 0;
                while (c(p) !== undefined) {
                    let v4 = null;
                    if (seen > 0) {
                        if (c(p) === '.' && seen < 4) p++;
                        else return null;
                    }
                    if (!digit(p)) return null;
                    while (digit(p)) {
                        const n = Number(c(p));
                        if (v4 === null) v4 = n;
                        else if (v4 === 0) return null;
                        else v4 = v4 * 10 + n;
                        if (v4 > 255) return null;
                        p++;
                    }
                    address[piece] = address[piece] * 256 + v4;
                    seen++;
                    if (seen === 2 || seen === 4) piece++;
                }
                if (seen !== 4) return null;
                break;
            } else if (c(p) === ':') {
                p++;
                if (c(p) === undefined) return null;
            } else if (c(p) !== undefined) {
                return null;
            }
            address[piece++] = value;
        }
        if (compress !== null) {
            let swaps = piece - compress;
            piece = 7;
            while (piece !== 0 && swaps > 0) {
                const t = address[compress + swaps - 1];
                address[compress + swaps - 1] = address[piece];
                address[piece] = t;
                piece--;
                swaps--;
            }
        } else if (piece !== 8) {
            return null;
        }
        // The longest run of zeros, of two pieces at least, becomes "::".
        let best = -1;
        let bestLength = 1;
        for (let i = 0; i < 8;) {
            if (address[i] !== 0) { i++; continue; }
            let j = i;
            while (j < 8 && address[j] === 0) j++;
            if (j - i > bestLength) { best = i; bestLength = j - i; }
            i = j;
        }
        let out = '';
        let ignore0 = false;
        for (let i = 0; i < 8; i++) {
            if (ignore0 && address[i] === 0) continue;
            ignore0 = false;
            if (best === i) { out += i === 0 ? '::' : ':'; ignore0 = true; continue; }
            out += address[i].toString(16);
            if (i !== 7) out += ':';
        }
        return '[' + out + ']';
    }

    function punycode(label) {
        const input = Array.from(label, (ch) => ch.codePointAt(0));
        let out = input.filter((cp) => cp < 0x80).map((cp) => String.fromCharCode(cp)).join('');
        const basic = out.length;
        let handled = basic;
        if (basic > 0) out += '-';
        let n = 128;
        let delta = 0;
        let bias = 72;
        const digit = (d) => String.fromCharCode(d + 22 + 75 * (d < 26));
        const adapt = (d, count, first) => {
            d = first ? Math.floor(d / 700) : d >> 1;
            d += Math.floor(d / count);
            let k = 0;
            while (d > 455) { d = Math.floor(d / 35); k += 36; }
            return k + Math.floor(36 * d / (d + 38));
        };
        while (handled < input.length) {
            const m = Math.min(...input.filter((cp) => cp >= n));
            delta += (m - n) * (handled + 1);
            n = m;
            for (const cp of input) {
                if (cp < n) delta++;
                if (cp === n) {
                    let q = delta;
                    for (let k = 36; ; k += 36) {
                        const t = k <= bias ? 1 : k >= bias + 26 ? 26 : k - bias;
                        if (q < t) break;
                        out += digit(t + (q - t) % (36 - t));
                        q = Math.floor((q - t) / (36 - t));
                    }
                    out += digit(q);
                    bias = adapt(delta, handled + 1, handled === basic);
                    delta = 0;
                    handled++;
                }
            }
            delta++;
            n++;
        }
        return 'xn--' + out;
    }

    function toASCIIDomain(domain) {
        const lower = domain.normalize('NFC').toLowerCase().replace(/[\u{3002}\u{FF0E}\u{FF61}]/gu, '.');
        return lower.split('.').map((label) => (/^[\x00-\x7F]*$/.test(label) ? label : punycode(label))).join('.');
    }

    function parseHost(input, notSpecial) {
        if (input[0] === '[') {
            return input[input.length - 1] === ']' ? parseIPv6(input.slice(1, -1)) : null;
        }
        if (notSpecial) {
            return FORBIDDEN_HOST.test(input) ? null : encode(input, inC0);
        }
        const domain = decodeUtf8(percentDecode(input));
        const ascii = toASCIIDomain(domain);
        if (ascii === '' || FORBIDDEN_DOMAIN.test(ascii)) return null;
        return endsInANumber(ascii) ? parseIPv4(ascii) : ascii;
    }

    // ---- the parser ------------------------------------------------------------

    const isAlpha = (c) => c !== undefined && /^[A-Za-z]$/.test(c);
    const isDriveLetter = (text) => text.length === 2 && isAlpha(text[0]) && (text[1] === ':' || text[1] === '|');
    const isNormalizedDriveLetter = (text) => text.length === 2 && isAlpha(text[0]) && text[1] === ':';
    const startsWithDriveLetter = (cps, p) => cps.length - p >= 2 && isAlpha(cps[p]) && (cps[p + 1] === ':' || cps[p + 1] === '|') &&
        (cps.length - p === 2 || '/\\?#'.includes(cps[p + 2]));
    const isSingleDot = (s) => s === '.' || s.toLowerCase() === '%2e';
    const isDoubleDot = (s) => ['..', '.%2e', '%2e.', '%2e%2e'].includes(s.toLowerCase());

    function shorten(url) {
        if (url.scheme === 'file' && url.path.length === 1 && isNormalizedDriveLetter(url.path[0])) return;
        url.path.pop();
    }

    function newRecord() {
        return { scheme: '', username: '', password: '', host: null, port: null, path: [], opaque: null, query: null, fragment: null };
    }

    function parse(input, base) {
        input = input.replace(/^[\x00-\x20]+|[\x00-\x20]+$/g, '').replace(/[\t\n\r]/g, '');
        const cps = Array.from(input);
        const url = newRecord();
        let state = 'schemeStart';
        let buffer = '';
        let atSign = false;
        let brackets = false;
        let passwordToken = false;
        const special = () => isSpecialScheme(url.scheme);
        const takeBase = () => {
            url.username = base.username;
            url.password = base.password;
            url.host = base.host;
            url.port = base.port;
        };
        for (let p = 0; ; p++) {
            const c = cps[p];
            switch (state) {
            case 'schemeStart':
                if (isAlpha(c)) { buffer += c.toLowerCase(); state = 'scheme'; }
                else { state = 'noScheme'; p--; }
                break;
            case 'scheme':
                if (c !== undefined && /^[A-Za-z0-9+\-.]$/.test(c)) {
                    buffer += c.toLowerCase();
                } else if (c === ':') {
                    url.scheme = buffer;
                    buffer = '';
                    if (url.scheme === 'file') state = 'file';
                    else if (special() && base && base.scheme === url.scheme) state = 'specialRelativeOrAuthority';
                    else if (special()) state = 'specialAuthoritySlashes';
                    else if (cps[p + 1] === '/') { state = 'pathOrAuthority'; p++; }
                    else { url.opaque = ''; state = 'opaquePath'; }
                } else {
                    buffer = '';
                    state = 'noScheme';
                    p = -1;
                }
                break;
            case 'noScheme':
                if (!base || (base.opaque !== null && c !== '#')) return null;
                if (base.opaque !== null && c === '#') {
                    url.scheme = base.scheme;
                    url.opaque = base.opaque;
                    url.query = base.query;
                    url.fragment = '';
                    state = 'fragment';
                } else {
                    state = base.scheme !== 'file' ? 'relative' : 'file';
                    p--;
                }
                break;
            case 'specialRelativeOrAuthority':
                if (c === '/' && cps[p + 1] === '/') { state = 'specialAuthorityIgnoreSlashes'; p++; }
                else { state = 'relative'; p--; }
                break;
            case 'pathOrAuthority':
                if (c === '/') state = 'authority';
                else { state = 'path'; p--; }
                break;
            case 'relative':
                url.scheme = base.scheme;
                if (c === '/' || (special() && c === '\\')) {
                    state = 'relativeSlash';
                } else {
                    takeBase();
                    url.path = base.path.slice();
                    url.query = base.query;
                    if (c === '?') { url.query = ''; state = 'query'; }
                    else if (c === '#') { url.fragment = ''; state = 'fragment'; }
                    else if (c !== undefined) { url.query = null; shorten(url); state = 'path'; p--; }
                }
                break;
            case 'relativeSlash':
                if (special() && (c === '/' || c === '\\')) state = 'specialAuthorityIgnoreSlashes';
                else if (c === '/') state = 'authority';
                else { takeBase(); state = 'path'; p--; }
                break;
            case 'specialAuthoritySlashes':
                if (c === '/' && cps[p + 1] === '/') { state = 'specialAuthorityIgnoreSlashes'; p++; }
                else { state = 'specialAuthorityIgnoreSlashes'; p--; }
                break;
            case 'specialAuthorityIgnoreSlashes':
                if (c !== '/' && c !== '\\') { state = 'authority'; p--; }
                break;
            case 'authority':
                if (c === '@') {
                    if (atSign) buffer = '%40' + buffer;
                    atSign = true;
                    for (const ch of buffer) {
                        if (ch === ':' && !passwordToken) { passwordToken = true; continue; }
                        const encoded = encode(ch, inUserinfo);
                        if (passwordToken) url.password += encoded;
                        else url.username += encoded;
                    }
                    buffer = '';
                } else if (c === undefined || c === '/' || c === '?' || c === '#' || (special() && c === '\\')) {
                    if (atSign && buffer === '') return null;
                    p -= Array.from(buffer).length + 1;
                    buffer = '';
                    state = 'host';
                } else {
                    buffer += c;
                }
                break;
            case 'host':
                if (c === ':' && !brackets) {
                    if (buffer === '') return null;
                    const host = parseHost(buffer, !special());
                    if (host === null) return null;
                    url.host = host;
                    buffer = '';
                    state = 'port';
                } else if (c === undefined || c === '/' || c === '?' || c === '#' || (special() && c === '\\')) {
                    p--;
                    if (special() && buffer === '') return null;
                    const host = parseHost(buffer, !special());
                    if (host === null) return null;
                    url.host = host;
                    buffer = '';
                    state = 'pathStart';
                } else {
                    if (c === '[') brackets = true;
                    if (c === ']') brackets = false;
                    buffer += c;
                }
                break;
            case 'port':
                if (c !== undefined && /^[0-9]$/.test(c)) {
                    buffer += c;
                } else if (c === undefined || c === '/' || c === '?' || c === '#' || (special() && c === '\\')) {
                    if (buffer !== '') {
                        const port = parseInt(buffer, 10);
                        if (port > 65535) return null;
                        url.port = SPECIAL[url.scheme] === port ? null : port;
                        buffer = '';
                    }
                    state = 'pathStart';
                    p--;
                } else {
                    return null;
                }
                break;
            case 'file':
                url.scheme = 'file';
                url.host = '';
                if (c === '/' || c === '\\') {
                    state = 'fileSlash';
                } else if (base && base.scheme === 'file') {
                    url.host = base.host;
                    url.path = base.path.slice();
                    url.query = base.query;
                    if (c === '?') { url.query = ''; state = 'query'; }
                    else if (c === '#') { url.fragment = ''; state = 'fragment'; }
                    else if (c !== undefined) {
                        url.query = null;
                        if (!startsWithDriveLetter(cps, p)) shorten(url);
                        else url.path = [];
                        state = 'path';
                        p--;
                    }
                } else {
                    state = 'path';
                    p--;
                }
                break;
            case 'fileSlash':
                if (c === '/' || c === '\\') {
                    state = 'fileHost';
                } else {
                    if (base && base.scheme === 'file') {
                        url.host = base.host;
                        if (!startsWithDriveLetter(cps, p) && base.path.length > 0 && isNormalizedDriveLetter(base.path[0])) {
                            url.path.push(base.path[0]);
                        }
                    }
                    state = 'path';
                    p--;
                }
                break;
            case 'fileHost':
                if (c === undefined || c === '/' || c === '\\' || c === '?' || c === '#') {
                    p--;
                    if (isDriveLetter(buffer)) {
                        state = 'path'; // the buffer starts the path
                    } else if (buffer === '') {
                        url.host = '';
                        state = 'pathStart';
                    } else {
                        let host = parseHost(buffer, false);
                        if (host === null) return null;
                        if (host === 'localhost') host = '';
                        url.host = host;
                        buffer = '';
                        state = 'pathStart';
                    }
                } else {
                    buffer += c;
                }
                break;
            case 'pathStart':
                if (special()) {
                    state = 'path';
                    if (c !== '/' && c !== '\\') p--;
                } else if (c === '?') {
                    url.query = '';
                    state = 'query';
                } else if (c === '#') {
                    url.fragment = '';
                    state = 'fragment';
                } else if (c !== undefined) {
                    state = 'path';
                    if (c !== '/') p--;
                }
                break;
            case 'path': {
                const slash = c === '/' || (special() && c === '\\');
                if (c === undefined || slash || c === '?' || c === '#') {
                    if (isDoubleDot(buffer)) {
                        shorten(url);
                        if (!slash) url.path.push('');
                    } else if (isSingleDot(buffer) && !slash) {
                        url.path.push('');
                    } else if (!isSingleDot(buffer)) {
                        if (url.scheme === 'file' && url.path.length === 0 && isDriveLetter(buffer)) buffer = buffer[0] + ':';
                        url.path.push(buffer);
                    }
                    buffer = '';
                    if (c === '?') { url.query = ''; state = 'query'; }
                    if (c === '#') { url.fragment = ''; state = 'fragment'; }
                } else {
                    buffer += encode(c, inPath);
                }
                break;
            }
            case 'opaquePath':
                if (c === '?') { url.query = ''; state = 'query'; }
                else if (c === '#') { url.fragment = ''; state = 'fragment'; }
                else if (c !== undefined) url.opaque += encode(c, inC0);
                break;
            case 'query':
                if (c === '#' || c === undefined) {
                    url.query += encode(buffer, special() ? inSpecialQuery : inQuery);
                    buffer = '';
                    if (c === '#') { url.fragment = ''; state = 'fragment'; }
                } else {
                    buffer += c;
                }
                break;
            case 'fragment':
                if (c !== undefined) url.fragment += encode(c, inFragment);
                break;
            }
            if (p >= cps.length) break; // past the end, and not sent back by a state
        }
        return url;
    }

    function serializeHost(url) {
        let out = '';
        if (url.username !== '' || url.password !== '') {
            out += url.username;
            if (url.password !== '') out += ':' + url.password;
            out += '@';
        }
        out += url.host;
        if (url.port !== null) out += ':' + url.port;
        return out;
    }

    function serializePath(url) {
        if (url.opaque !== null) return url.opaque;
        return url.path.map((segment) => '/' + segment).join('');
    }

    function serialize(url) {
        let out = url.scheme + ':';
        if (url.host !== null) out += '//' + serializeHost(url);
        else if (url.opaque === null && url.path.length > 1 && url.path[0] === '') out += '/.';
        out += serializePath(url);
        if (url.query !== null) out += '?' + url.query;
        if (url.fragment !== null) out += '#' + url.fragment;
        return out;
    }

    function originOf(url) {
        if (url.scheme === 'blob') {
            const inner = parse(serializePath(url), null);
            return inner && (inner.scheme === 'http' || inner.scheme === 'https') ? originOf(inner) : 'null';
        }
        if (isSpecialScheme(url.scheme) && url.scheme !== 'file') {
            return url.scheme + '://' + url.host + (url.port !== null ? ':' + url.port : '');
        }
        return 'null';
    }

    // ---- application/x-www-form-urlencoded --------------------------------------

    function parseForm(text) {
        const list = [];
        for (const sequence of text.split('&')) {
            if (sequence === '') continue;
            const at = sequence.indexOf('=');
            const name = at < 0 ? sequence : sequence.slice(0, at);
            const value = at < 0 ? '' : sequence.slice(at + 1);
            list.push([decodeUtf8(percentDecode(name.replace(/\+/g, ' '))), decodeUtf8(percentDecode(value.replace(/\+/g, ' ')))]);
        }
        return list;
    }

    const serializeForm = (list) => list.map(([name, value]) => encode(name, inForm, true) + '=' + encode(value, inForm, true)).join('&');

    // ---- URLSearchParams ---------------------------------------------------------

    const LIST = Symbol('list');
    const OWNER = Symbol('url');

    function update(params) {
        const owner = params[OWNER];
        if (!owner) return;
        const text = serializeForm(params[LIST]);
        owner.query = text === '' ? null : text;
    }

    class URLSearchParams {
        constructor(init = '') {
            this[LIST] = [];
            this[OWNER] = null;
            if (init instanceof URLSearchParams) {
                this[LIST] = init[LIST].map((pair) => pair.slice());
            } else if ((typeof init === 'object' && init !== null) || typeof init === 'function') {
                if (typeof init[Symbol.iterator] === 'function') {
                    for (const pair of init) {
                        const items = Array.from(pair);
                        if (items.length !== 2) {
                            throw new TypeError("Failed to construct 'URLSearchParams': a pair needs exactly two elements");
                        }
                        this[LIST].push([toUSV(items[0]), toUSV(items[1])]);
                    }
                } else {
                    for (const key of Object.keys(init)) this[LIST].push([toUSV(key), toUSV(init[key])]);
                }
            } else {
                let text = toUSV(init);
                if (text[0] === '?') text = text.slice(1);
                this[LIST] = parseForm(text);
            }
        }

        get size() { return this[LIST].length; }

        append(name, value) {
            this[LIST].push([toUSV(name), toUSV(value)]);
            update(this);
        }

        delete(name, value) {
            name = toUSV(name);
            const match = value === undefined ? null : toUSV(value);
            this[LIST] = this[LIST].filter((pair) => pair[0] !== name || (match !== null && pair[1] !== match));
            update(this);
        }

        get(name) {
            name = toUSV(name);
            const pair = this[LIST].find((item) => item[0] === name);
            return pair ? pair[1] : null;
        }

        getAll(name) {
            name = toUSV(name);
            return this[LIST].filter((pair) => pair[0] === name).map((pair) => pair[1]);
        }

        has(name, value) {
            name = toUSV(name);
            const match = value === undefined ? null : toUSV(value);
            return this[LIST].some((pair) => pair[0] === name && (match === null || pair[1] === match));
        }

        set(name, value) {
            name = toUSV(name);
            value = toUSV(value);
            const at = this[LIST].findIndex((pair) => pair[0] === name);
            if (at < 0) {
                this[LIST].push([name, value]);
            } else {
                this[LIST][at][1] = value;
                this[LIST] = this[LIST].filter((pair, i) => i <= at || pair[0] !== name);
            }
            update(this);
        }

        sort() {
            // By code units, and stable, as the standard asks.
            this[LIST] = this[LIST].map((pair, i) => [pair, i]).sort((a, b) =>
                (a[0][0] < b[0][0] ? -1 : a[0][0] > b[0][0] ? 1 : a[1] - b[1])).map((item) => item[0]);
            update(this);
        }

        forEach(callback, thisArg) {
            for (let i = 0; i < this[LIST].length; i++) {
                const [name, value] = this[LIST][i];
                callback.call(thisArg, value, name, this);
            }
        }

        *entries() { for (let i = 0; i < this[LIST].length; i++) yield this[LIST][i].slice(); }
        *keys() { for (let i = 0; i < this[LIST].length; i++) yield this[LIST][i][0]; }
        *values() { for (let i = 0; i < this[LIST].length; i++) yield this[LIST][i][1]; }
        [Symbol.iterator]() { return this.entries(); }

        toString() { return serializeForm(this[LIST]); }
    }

    // ---- URL ---------------------------------------------------------------------

    const RECORD = Symbol('record');
    const PARAMS = Symbol('params');
    const stripNewlines = (text) => text.replace(/[\t\n\r]/g, '');

    function parseWithBase(url, base) {
        let baseRecord = null;
        if (base !== undefined) {
            baseRecord = parse(toUSV(base), null);
            if (!baseRecord) return null;
        }
        return parse(toUSV(url), baseRecord);
    }

    function adopt(target, record) {
        target[RECORD] = record;
        const params = target[PARAMS];
        params[LIST] = record.query ? parseForm(record.query) : [];
        params[OWNER] = record;
    }

    const cannotHaveCredentialsOrPort = (url) => url.host === null || url.host === '' || url.scheme === 'file';

    function setPort(url, digits) {
        if (digits === '') return true;
        const port = parseInt(digits, 10);
        if (port > 65535) return false;
        url.port = SPECIAL[url.scheme] === port ? null : port;
        return true;
    }

    // The host and hostname setters: the host state of the parser, told to stop
    // after the host, or after the port.
    function setHost(url, value, withPort) {
        if (url.opaque !== null) return;
        const special = isSpecialScheme(url.scheme);
        const cps = Array.from(stripNewlines(value));
        let buffer = '';
        let brackets = false;
        for (let p = 0; ; p++) {
            const c = cps[p];
            if (url.scheme !== 'file' && c === ':' && !brackets) {
                if (!withPort || buffer === '') return;
                const host = parseHost(buffer, !special);
                if (host === null) return;
                url.host = host;
                let digits = '';
                for (p++; cps[p] !== undefined && /[0-9]/.test(cps[p]); p++) digits += cps[p];
                setPort(url, digits);
                return;
            }
            if (c === undefined || c === '/' || c === '?' || c === '#' || (special && c === '\\')) {
                if (url.scheme === 'file') {
                    let host = buffer === '' ? '' : parseHost(buffer, false);
                    if (host === null) return;
                    if (host === 'localhost') host = '';
                    url.host = host;
                    return;
                }
                if (special && buffer === '') return;
                if (buffer === '' && (url.username !== '' || url.password !== '' || url.port !== null)) return;
                const host = parseHost(buffer, !special);
                if (host === null) return;
                url.host = host;
                return;
            }
            if (c === '[') brackets = true;
            if (c === ']') brackets = false;
            buffer += c;
        }
    }

    // The pathname setter: the path start state of the parser, where ? and # are
    // a part of the path.
    function setPath(url, value) {
        url.path = [];
        const cps = Array.from(stripNewlines(value));
        const special = isSpecialScheme(url.scheme);
        let p = 0;
        if (special) {
            if (cps[0] === '/' || cps[0] === '\\') p = 1;
        } else if (cps.length > 0) {
            if (cps[0] === '/') p = 1;
        } else {
            if (url.host === null) url.path.push('');
            return;
        }
        let buffer = '';
        for (; ; p++) {
            const c = cps[p];
            const slash = c === '/' || (special && c === '\\');
            if (c === undefined || slash) {
                if (isDoubleDot(buffer)) {
                    shorten(url);
                    if (!slash) url.path.push('');
                } else if (isSingleDot(buffer) && !slash) {
                    url.path.push('');
                } else if (!isSingleDot(buffer)) {
                    if (url.scheme === 'file' && url.path.length === 0 && isDriveLetter(buffer)) buffer = buffer[0] + ':';
                    url.path.push(buffer);
                }
                buffer = '';
                if (c === undefined) return;
            } else {
                buffer += encode(c, inPath);
            }
        }
    }

    class URL {
        constructor(url, base) {
            if (arguments.length < 1) throw new TypeError("Failed to construct 'URL': 1 argument required, but only 0 present.");
            const record = parseWithBase(url, base);
            if (!record) throw new TypeError("Failed to construct 'URL': Invalid URL");
            this[PARAMS] = new URLSearchParams();
            adopt(this, record);
        }

        static canParse(url, base) { return parseWithBase(url, base) !== null; }

        static parse(url, base) {
            try {
                return new URL(url, base);
            } catch {
                return null;
            }
        }

        get href() { return serialize(this[RECORD]); }
        set href(value) {
            const record = parse(toUSV(value), null);
            if (!record) throw new TypeError("Failed to set the 'href' property on 'URL': Invalid URL");
            adopt(this, record);
        }

        get origin() { return originOf(this[RECORD]); }

        get protocol() { return this[RECORD].scheme + ':'; }
        set protocol(value) {
            const url = this[RECORD];
            const match = /^([A-Za-z][A-Za-z0-9+\-.]*)(:|$)/.exec(stripNewlines(toUSV(value)));
            if (!match) return;
            const scheme = match[1].toLowerCase();
            if (isSpecialScheme(url.scheme) !== isSpecialScheme(scheme)) return;
            if (scheme === 'file' && (url.username !== '' || url.password !== '' || url.port !== null)) return;
            if (url.scheme === 'file' && url.host === '') return;
            url.scheme = scheme;
            if (url.port === SPECIAL[scheme]) url.port = null;
        }

        get username() { return this[RECORD].username; }
        set username(value) {
            const url = this[RECORD];
            if (!cannotHaveCredentialsOrPort(url)) url.username = encode(toUSV(value), inUserinfo);
        }

        get password() { return this[RECORD].password; }
        set password(value) {
            const url = this[RECORD];
            if (!cannotHaveCredentialsOrPort(url)) url.password = encode(toUSV(value), inUserinfo);
        }

        get host() {
            const url = this[RECORD];
            if (url.host === null) return '';
            return url.port === null ? url.host : url.host + ':' + url.port;
        }
        set host(value) { setHost(this[RECORD], toUSV(value), true); }

        get hostname() { return this[RECORD].host === null ? '' : this[RECORD].host; }
        set hostname(value) { setHost(this[RECORD], toUSV(value), false); }

        get port() { return this[RECORD].port === null ? '' : String(this[RECORD].port); }
        set port(value) {
            const url = this[RECORD];
            if (cannotHaveCredentialsOrPort(url)) return;
            const text = stripNewlines(toUSV(value));
            if (text === '') { url.port = null; return; }
            const digits = /^[0-9]*/.exec(text)[0];
            setPort(url, digits);
        }

        get pathname() { return serializePath(this[RECORD]); }
        set pathname(value) {
            const url = this[RECORD];
            if (url.opaque !== null) return;
            setPath(url, toUSV(value));
        }

        get search() {
            const query = this[RECORD].query;
            return query === null || query === '' ? '' : '?' + query;
        }
        set search(value) {
            const url = this[RECORD];
            let text = toUSV(value);
            if (text === '') {
                url.query = null;
                this[PARAMS][LIST] = [];
                return;
            }
            if (text[0] === '?') text = text.slice(1);
            url.query = encode(stripNewlines(text), isSpecialScheme(url.scheme) ? inSpecialQuery : inQuery);
            this[PARAMS][LIST] = parseForm(url.query);
        }

        get searchParams() { return this[PARAMS]; }

        get hash() {
            const fragment = this[RECORD].fragment;
            return fragment === null || fragment === '' ? '' : '#' + fragment;
        }
        set hash(value) {
            const url = this[RECORD];
            let text = toUSV(value);
            if (text === '') { url.fragment = null; return; }
            if (text[0] === '#') text = text.slice(1);
            url.fragment = encode(stripNewlines(text), inFragment);
        }

        toString() { return this.href; }
        toJSON() { return this.href; }
    }

    for (const [object, name] of [[URL, 'URL'], [URLSearchParams, 'URLSearchParams']]) {
        Object.defineProperty(object.prototype, Symbol.toStringTag, { value: name, configurable: true });
        Object.defineProperty(global, name, { value: object, writable: true, configurable: true, enumerable: false });
    }
})(globalThis);

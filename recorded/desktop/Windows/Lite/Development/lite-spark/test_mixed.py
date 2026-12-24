"""Compare mixed-character clips using the recorded Lua pack and an in-memory player."""
import argparse
import ctypes as c
import ctypes.util
import hashlib
import json
import os
from pathlib import Path
import zipfile

import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
PINS = {
    'Catalog': '9f4019d5754aaad40699047702651a6bb09009d09c839c65c3c0231c8236fc86',
    'Recorded': 'c07c45d33e480e617b9c388e0abf4996e44d1247565a54d72e80bc9a15dff230',
    'Index': '25d12c180a7287979e041037ced96ecae429a172cfd2b0642a8dcda778a22718',
    'Controls': '1f5c157739c3c8f451840cda3983dbce844d3b04500061b3457def5ac04513ff',
    'Enable': '1055bd3c989ae6a727fa4fd79dc13ff7d7a39d790b56162001a2acc96d4de712',
}


def pinned(data, digest):
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError('Unexpected source for '+digest)
    return data


# Use the same Lua checks when reopening a verified, older infill ZIP.
PAIRED_CATALOG = '1c9e5b1450b29bed23dd4d359b51f4998470c8f8da593b08505ddb175072f5c0'
CLASS_CATALOG = '5939f8f4d59d869e6813f4304cc19c444eb8609d6db16034ac8e3d2e8e052c34'
PREVIOUS_CATALOG = '3f15ce43f9fd7dc8368755b42064edcf37e746314802ffb51527b891ccf36991'


def comparison(pack):
    with zipfile.ZipFile(pack) as package:
        blobs = {}
        for stem, digest in PINS.items():
            addon = 'DMSpeaksLiteQuestNames' if stem=='Enable' else 'DMSpeaksLiteQuest'
            payload = package.read(f'{addon}/{stem}.lua')
            if stem == 'Catalog':
                actual = hashlib.sha256(payload).hexdigest()
                if actual in (PREVIOUS_CATALOG,CLASS_CATALOG,PAIRED_CATALOG):
                    digest = actual
            blobs[stem.lower()] = pinned(payload, digest)
    personal = pinned((ROOT.parent/'companion/Personal.lua').read_bytes(),
                      '15708477945ad2e29d4b2b30119f74f1654c3525a30a80ff3cb7444e033b047f')
    recovered = json.loads(pinned((ROOT/'infills/name-recovery/names.json').read_bytes(),
                           'd20c82527e158af4ce911292110092b539ad07c392dc9db544bb7ab8da2ab7fc'))['lines']
    fields = ''.join(f'["{key}"]={row["clips"][0]["number"]},' for key,row in sorted(recovered.items()))
    blobs['overlay'] = personal.replace(b'--[[fixed-clips]]',fields.encode())
    source = ('local fixed={'+fields+'}\n').encode() + (ROOT/'test_mixed.lua').read_bytes()
    result = execute(blobs,source)
    mixed, rows = {}, {}
    for entry in result.split('\n'):
        parts = entry.split('\t')
        if len(parts)==4:
            key,kind,value,files = parts
            rows.setdefault(key,[]).append([kind,value,files])
        else:
            key,profession,race,sex,named,files,caption = parts
            mixed.setdefault(key,[]).append([profession,race,sex,named=='1',files,caption])
    choices, cases = {PAIRED_CATALOG:(8107,5986),CLASS_CATALOG:(8097,5959)}.get(actual,(8087,5959))
    if (len(rows),sum(map(len,rows.values())),len(mixed),sum(map(len,mixed.values()))) != (4021,choices,1434,cases):
        raise ValueError('Incomplete reference coverage')
    return dict(rows=rows,mixed=mixed)


def execute(blobs, program):
    """Run only the verified Lua scripts in a fresh Lua 5.4 state."""
    lib = c.CDLL(ctypes.util.find_library('lua5.4') or 'liblua5.4.so.0')
    ptr, integer, string = c.c_void_p, c.c_int, c.c_char_p

    def bind(name, result, *arguments):
        op = getattr(lib,name)
        op.argtypes, op.restype = arguments, result
        return op

    new = bind('luaL_newstate',ptr)
    init = bind('luaL_openlibs',None,ptr)
    close = bind('lua_close',None,ptr)
    to_string = bind('lua_tolstring',string,ptr,integer,ptr)
    push = bind('lua_pushlstring',ptr,ptr,string,c.c_size_t)
    define = bind('lua_setglobal',None,ptr,string)
    load = bind('luaL_loadstring',integer,ptr,string)
    call = bind('lua_pcallk',integer,ptr,integer,integer,integer,c.c_ssize_t,ptr)
    state = new()
    if not state:
        raise MemoryError()
    try:
        init(state)
        for key,data in blobs.items():
            push(state,data,len(data))
            define(state,key.encode())
        if load(state,program) or call(state,0,1,0,0,None):
            raise RuntimeError(to_string(state,-1,None).decode())
        return to_string(state,-1,None).decode()
    finally:
        close(state)


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pack',type=Path)
    parser.add_argument('companion',type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        oracle = Path(tmp)/'reference.json'
        oracle.write_text(json.dumps(comparison(args.pack),ensure_ascii=False),encoding='utf8')
        subprocess.run([str(args.companion.resolve()),'-platform','offscreen','--test',
                        '--pack',str(args.pack.resolve()),'--reference',str(oracle)],
                       check=True,env={**os.environ,'LITE_TEST_SWITCH':'1'})


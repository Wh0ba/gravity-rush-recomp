"""Offline translation of the whole corpus.
usage: python build_all.py [-j N] [--no-opt]
  corpus/<hash>.gxp  ->  out/<hash>.spv  out/<hash>.json  out/glsl/<hash>.<stage>.glsl  out/manifest.json"""
import glob, json, os, subprocess, sys, hashlib, concurrent.futures as cf, time, tempfile
from pathlib import Path
import dsb, program
HERE = os.path.dirname(os.path.abspath(__file__))
GLSLANG = os.environ.get('GLSLANG') or os.path.join(HERE, '..', 'third_party', 'glslang', 'bin', 'glslang.exe')
FORMAT_VERSION = 1


def one(path, opt=True):
    h = os.path.basename(path)[:-4]
    gb = open(path, 'rb').read()
    rec = dict(hash=h, ok=False)
    variant_spv = Path(HERE) / 'out' / f'{h}.dsb.spv'
    variant_spv.unlink(missing_ok=True)
    try:
        src, refl = program.translate(gb)
    except Exception as e:
        rec['error'] = f'{type(e).__name__}: {e}'
        return rec
    stage = refl['stage']
    os.makedirs(f'{HERE}/out/glsl', exist_ok=True)
    gl = f'{HERE}/out/glsl/{h}.{stage[:4]}.glsl'
    open(gl, 'w').write(src)
    spv = f'{HERE}/out/{h}.spv'
    cmd = [GLSLANG, '-V', '--target-env', 'vulkan1.1', '--spirv-val', '-S', 'frag' if stage == 'fragment' else 'vert', '-o', spv] + (['-O'] if opt else []) + [gl]
    def compile_module(command, output):
        r = subprocess.run(command, capture_output=True, text=True)
        log = r.stdout + r.stderr
        if r.returncode or 'SPIRV-Tools Validation Errors' in log:
            raise ValueError('glslang: ' + log[:400])
        data = Path(output).read_bytes()
        if len(data) <= 20 or len(data) % 4 or data[:4] != b'\x03\x02\x23\x07':
            raise ValueError('invalid SPIR-V output')
        return data

    try:
        spirv = compile_module(cmd, spv)
        variant = dsb.make_variant(src, refl)
        if variant is not None:
            with tempfile.TemporaryDirectory(dir=variant_spv.parent) as tmp:
                temporary_glsl = Path(tmp) / 'shader.glsl'
                temporary_spv = Path(tmp) / variant_spv.name
                temporary_glsl.write_text(variant, encoding='utf-8')
                variant_cmd = cmd.copy()
                variant_cmd[variant_cmd.index('-o') + 1] = temporary_spv
                variant_cmd[-1] = temporary_glsl
                data = compile_module(variant_cmd, temporary_spv)
                temporary_spv.replace(variant_spv)
            refl.update(dsb_size=len(data), dsb_sha1=hashlib.sha1(data).hexdigest()[:16])
            rec['dsb_size'] = len(data)
    except (OSError, ValueError) as e:
        rec['error'] = str(e)
        return rec
    refl.pop('smp_log', None)
    refl.update(format_version=FORMAT_VERSION, hash=h, gxp_size=len(gb), entry='main', spirv_file=f'{h}.spv',
                spirv_sha1=hashlib.sha1(spirv).hexdigest()[:16], spirv_size=len(spirv))
    json.dump(refl, open(f'{HERE}/out/{h}.json', 'w'), indent=1, sort_keys=True)
    try:
        import ubextent; ubextent.patch_json(f'{HERE}/out/{h}.json', spv)   # uniform_buffers[].used_words (see ubextent.py)
    except Exception as e:
        rec['ubextent_error'] = f'{type(e).__name__}: {e}'
    rec.update(ok=True, stage=stage, spirv_size=refl['spirv_size'])
    return rec


def main():
    opt = '--no-opt' not in sys.argv
    t0 = time.time()
    files = sorted(glob.glob(f'{HERE}/corpus/*.gxp'))
    idx = {x['hash']: x for x in json.load(open(f'{HERE}/corpus/index.json'))}
    recs = []
    with cf.ThreadPoolExecutor(8) as ex:
        for r in ex.map(lambda p: one(p, opt), files): recs.append(r)
    man = []
    for r in recs:
        e = dict(idx.get(r['hash'], {}))
        e.update(r)
        man.append(e)
    ok = sum(1 for r in recs if r['ok'])
    json.dump(dict(format_version=FORMAT_VERSION, count=len(man), translated=ok, shaders=man),
              open(f'{HERE}/out/manifest.json', 'w'), indent=1)
    print(f'{ok}/{len(recs)} shaders translated, validated ({time.time() - t0:.0f}s)')
    for r in recs:
        if not r['ok']: print('FAIL', r['hash'], r.get('error', '')[:200])
    return int(ok != len(recs))


if __name__ == '__main__':
    sys.exit(main())

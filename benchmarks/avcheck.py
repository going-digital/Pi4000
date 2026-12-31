"""Consume Copperline frame dumps without retaining a full video on disk."""
import argparse
import json
import subprocess
import tempfile
import time
from pathlib import Path
from PIL import Image
import numpy as np


def capture(command, out, count, timeout):
    out = Path(out).resolve()
    thumbs = out / 'frames'
    thumbs.mkdir()
    wav = out / 'audio.wav'
    start = time.monotonic()
    with tempfile.TemporaryDirectory(dir=out) as tmp, (out/'copperline.log').open('w') as log, \
            (out/'visual.csv').open('w', buffering=1) as data:
        args = command + ['--audio-wav', str(wav), '--dump-frames', tmp, '--dump-count', str(count)]
        data.write('frame,mean,sd,change,red,green,blue\n')
        prev = None
        i = 0
        with subprocess.Popen(args, stdout=log, stderr=subprocess.STDOUT) as proc:
            try:
                while i < count:
                    if time.monotonic() - start > timeout:
                        raise TimeoutError('capture deadline exceeded')
                    path = Path(tmp) / f'frame-{i:06d}.png'
                    if not (Path(tmp) / f'frame-{i+1:06d}.png').exists():
                        if proc.poll() is None:
                            time.sleep(0.04)
                            continue
                        if not path.exists():
                            raise RuntimeError(f'capture stopped at frame {i}, see {log.name}')
                    with Image.open(path) as im:
                        small = np.asarray(im.convert('RGB').resize((64,48),Image.Resampling.BOX), dtype=np.float32)
                        if i % 50 == 0:
                            im.convert('RGB').resize((256,192)).save(thumbs / f'{i:06d}.jpg', quality=86)
                    path.unlink()
                    change = np.abs(small-prev).mean() if prev is not None else 0
                    metrics = [small.mean(), small.std(), change, *small.mean(axis=(0,1))]
                    data.write(str(i) + ',' + ','.join(f'{v:.4f}' for v in metrics) + '\n')
                    prev = small
                    i += 1
                if proc.wait(timeout=15):
                    raise RuntimeError(f'Copperline failed, see {log.name}')
            finally:
                if proc.poll() is None:
                    proc.kill()


PAL_HZ = 49.9196


def audio(path):
    """Copperline rc.1 writes WAVE_FORMAT_EXTENSIBLE, float32 stereo."""
    with path.open('rb') as f:
        h = f.read(68)
    if (h[:4] != b'RIFF' or h[8:16] != b'WAVEfmt ' or h[20:24] != b'\xfe\xff\x02\x00'
            or int.from_bytes(h[24:28], 'little') != 44100 or h[44:46] != b'\x03\x00'
            or h[60:64] != b'data' or int.from_bytes(h[64:68], 'little') != path.stat().st_size-68):
        raise ValueError('incomplete or unsupported Copperline WAV')
    return np.memmap(path, dtype='<f4', mode='r', offset=68).reshape(-1, 2)


def spans(mask, hz, minimum):
    edges = np.flatnonzero(np.diff(np.r_[False, mask, False]))
    return [[round(a/hz, 3), round(b/hz, 3)] for a, b in edges.reshape(-1, 2)
            if b-a >= minimum*hz]


def measure(v, samples):
    if not len(v) or not np.array_equal(v[:, 0], np.arange(len(v))):
        raise ValueError('missing video frames')
    if not np.isfinite(samples).all() or len(samples) < 4410:
        raise ValueError('invalid audio')
    blocks = samples[:len(samples)//4410*4410].reshape(-1, 4410, 2)
    rms = np.max(blocks.std(axis=1, dtype=np.float64), axis=1)
    # Ignore isolated drive clicks outside sustained programme audio.
    run = np.convolve((rms > .001).astype(int), np.ones(5, dtype=int), 'valid')
    active = np.flatnonzero(run == 5)
    silent = rms < .0001
    if len(active):
        active = np.r_[active, active[-1]+4]
        silent[:active[0]] = False
        silent[active[-1]+1:] = False
    else:
        silent[:] = False
    seconds = len(samples)/44100
    hz = len(v)/seconds
    holds = spans(v[:, 3] < .02, hz, 4)
    def audible(pair):
        if not len(active):
            return 0
        lo = max(active[0], int(pair[0]*10))
        hi = min(active[-1]+1, int(pair[1]*10))
        return int(np.count_nonzero(rms[lo:hi] > .001))
    return dict(tail_dc=blocks[-1].mean(axis=0, dtype=np.float64).tolist(), frames=len(v), seconds=round(seconds, 3), fps=round(hz, 5),
                clock_error_seconds=round(seconds-len(v)/PAL_HZ, 4),
                audio_window=[int(active[0])/10, int(active[-1]+1)/10] if len(active) else [],
                peak=float(np.max(np.abs(samples))), gaps=spans(silent, 10, .5),
                still_with_audio=[p for p in holds if audible(p) >= 30],
                dark=spans(v[:, 1]+v[:, 2] < 3, hz, 1),
                flashes=spans((v[:, 3] > 60) & (np.r_[v[1:, 3], 0] > 60), hz, 0))


def features(mono, rate):
    """Twenty log spectral fingerprints per second, shared bands below 3.5 kHz."""
    n = rate//20
    chunks = mono[:len(mono)//n*n].reshape(-1, n)
    bands = [2, 4, 6, 9, 13, 18, 25, 34, 46, 60, 75, 95, 120, 150, 175]
    result = []
    for batch in np.array_split(chunks, max(1, len(chunks)//400)):
        amp = np.abs(np.fft.rfft(batch*np.hanning(n)))[:, :175]/n
        result.append(np.log(.00001 + np.add.reduceat(amp, bands[:-1], axis=1)))
    return np.concatenate(result)


def unit(x, axes):
    x = x-x.mean(axis=axes, keepdims=True)
    return x / np.maximum(1e-8, np.sqrt((x*x).sum(axis=axes, keepdims=True)))


def anchors(track, ref):
    """Match non-overlapping 10s windows, rejecting repeated or weak matches."""
    if min(len(track),len(ref)) < 200:
        return []
    windows = np.lib.stride_tricks.sliding_window_view(ref, 200, axis=0)
    windows = unit(windows, 2).astype('f')
    hits = []
    for t in range(0, len(track)-199, 200):
        part = unit(track[t:t+200].T, 1).astype('f')
        scores = np.einsum('ijk,jk->i', windows, part)/len(part)
        i = int(scores.argmax())
        other = np.max(scores[np.abs(np.arange(len(scores))-i)>20], initial=-1)
        if scores[i] > .42 and scores[i]-other > .08:
            hits.append(((t+100)/20, (i+100)/20, round(float(scores[i]), 3)))
    # Repeated bars can match tens of seconds away. Accept only a common
    # timeline, leaving edited or ambiguous parts of the score unassessed.
    if len(hits) >= 3:
        offset = np.median([b-a for a,b,_ in hits])
        hits = [(a,b,c) for a,b,c in hits if abs(b-a-offset) <= 3]
    return hits


def compare(out, pcm, gray=None):
    """Reference mono 8k s16le and optional 32x24 10 Hz gray, common time origin."""
    samples = audio(out/'audio.wav')
    track = features(samples.mean(axis=1), 44100)
    ref = features(np.fromfile(pcm, '<i2').astype(float)/32768, 8000)
    hits = anchors(track, ref)
    result = dict(audio_anchors=hits, visual_cues=[], timing='no matched video')
    if not hits or not gray:
        return result
    frames = np.fromfile(gray, 'u1').reshape(-1, 24, 32)
    # Estimate letterboxing from the reference's average active picture.
    y, x = np.where(frames.mean(axis=0) > 12)
    if not len(y):
        return result
    small = frames[:, y.min():y.max()+1, x.min():x.max()+1]
    pictures = unit(small.astype('f'), (1, 2))
    for path in sorted((out/'frames').glob('*.jpg')):
        t = int(path.stem)/PAL_HZ
        a, b, _ = min(hits, key=lambda p: abs(t-p[0]))
        if abs(a-t) > 5:
            continue
        expected = b+t-a
        with Image.open(path) as im:
            pic = np.asarray(im.convert('L').crop((5, 24, 251, 168)).resize(
                (small.shape[2], small.shape[1])), dtype='f')
        if pic.std() < 10:
            continue
        left = max(0, round((expected-15)*10))
        segment = pictures[left:round((expected+15)*10)]
        if not len(segment):
            continue
        scores = np.einsum('ijk,jk->i', segment, unit(pic, (0, 1)))
        i = int(scores.argmax())
        other = np.max(scores[np.abs(np.arange(len(scores))-i)>6], initial=-1)
        if scores[i] >= .78 and scores[i]-other > .06:
            video = (left+i)/10
            result['visual_cues'].append([round(t, 2), round(expected, 2), video,
                                          round(video-expected, 2), round(float(scores[i]), 3)])
    result.update(summarize(result['visual_cues']))
    return result


def summarize(cues):
    """Conservative triage. Ignore isolated ambiguous matches and short spans."""
    if len(cues) < 10 or cues[-1][0]-cues[0][0] < 30:
        return {'timing': 'insufficient scene coverage'}
    offsets = np.asarray([row[3] for row in cues])
    n = max(5, len(cues)//4)
    delta = np.median(offsets[-n:])-np.median(offsets[:n])
    return dict(median_seconds=round(float(np.median(offsets)), 3),
                late_minus_early_seconds=round(float(delta), 3),
                timing='review offset or drift' if abs(delta) >= .25 or
                abs(np.median(offsets)) >= .25 else 'below review threshold')


def analyse(out, job, markers):
    v = np.loadtxt(out/'visual.csv', delimiter=',', skiprows=1, ndmin=2)
    report = measure(v, audio(out/'audio.wav'))
    if job == 'state':
        status = 'disk ending needs review'
    elif sorted(markers) == ['pb-end-'+job+'-1', 'pb-start-'+job+'-1']:
        status = 'returned'
    elif markers == ['pb-start-'+job+'-1']:
        status = 'no return'
    else:
        status = 'launcher failure'
    report.update(job=job, status=status, markers=markers)
    if not report['audio_window'] or abs(report['clock_error_seconds']) > .1:
        report['status'] = 'invalid capture'
    (out/'analysis.json').write_text(json.dumps(report, indent=2)+'\n')
    return report


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description='Match a capture to a local reference recording')
    cli.add_argument('out', type=Path)
    cli.add_argument('pcm', type=Path)
    cli.add_argument('gray', type=Path, nargs='?')
    args = cli.parse_args()
    result = compare(args.out, args.pcm, args.gray)
    (args.out/'comparison.json').write_text(json.dumps(result, indent=2)+'\n')
    print(len(result['audio_anchors']), 'audio matches,', len(result['visual_cues']), 'scene matches')
    if not result['audio_anchors'] or (args.gray and not result['visual_cues']):
        raise SystemExit('Insufficient matches')

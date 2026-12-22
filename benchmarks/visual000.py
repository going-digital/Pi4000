# SPDX-License-Identifier: MIT
"""Screen features for the PAL photographic corpus. All coordinates are normalised."""
import numpy as np


def runs(mask, gap=1):
    idx = np.flatnonzero(mask)
    if not len(idx):
        return []
    return np.split(idx, np.flatnonzero(np.diff(idx)>gap)+1)


def register_word(image):
    """Fit a 17-line red ruler and independently read 16 grey bands at three taps."""
    im = np.asarray(image.convert('RGB').resize((160,600)),dtype=np.int16)
    values = []
    uncertain = []
    for x in (64,80,96):
        rgb = np.median(im[:,x-2:x+3],axis=1)
        red = rgb[:,0]-rgb[:,1:].mean(axis=1)
        marks = [int(a[red[a].argmax()]) for a in runs(red>36,3)]
        sequences = [marks[i:i+17] for i in range(len(marks)-16)
                     if all(12<=b-a<=22 for a,b in zip(marks[i:i+16],marks[i+1:i+17]))]
        if len(sequences)!=1:
            raise ValueError('no unique 16-bit ruler')
        lines = np.array(sequences[0])
        if np.max(np.abs(lines-np.linspace(lines[0],lines[-1],17)))>3.5:
            raise ValueError('uneven bit pitch')
        levels = np.array([np.median(rgb[y-2:y+3],axis=0)
                           for y in (lines[:-1]+lines[1:])//2])
        intensity = levels.mean(axis=1)
        uncertain.append((intensity>108)&(intensity<153))
        if np.ptp(levels,axis=1).max()>54:
            raise ValueError('unclear bit levels')
        values.append(np.packbits(intensity>=128).tobytes().hex())
    if (np.sum(uncertain,axis=0)>1).any():
        raise ValueError('unclear bit levels')
    if len(set(values))!=1:
        raise ValueError('inconsistent bit columns')
    return values[0]


def features(image):
    # Reduce before differencing to suppress camera noise. Fading to black
    # near a CRT edge otherwise looks like an extra horizontal/vertical bar.
    x = np.asarray(image.convert('RGB').resize((320,240)),dtype=np.float32)
    x = x.reshape(120,2,160,2,3)
    edge_x = np.abs(x[:,:,1:]-x[:,:,:-1]).max(axis=4).mean(axis=(1,3))
    edge_y = np.abs(x[1:]-x[:-1]).max(axis=4).mean(axis=(1,3))
    edges = np.stack((np.pad(edge_x,((0,0),(0,1))),
                      np.pad(edge_y,((0,1),(0,0)))),axis=2)
    edges = np.maximum(edges-10,0)
    # Opponent colours cancel most screen glare and brightness differences.
    rgb = x.mean(axis=(1,3))
    opp = rgb-np.roll(rgb,1,axis=2)
    hue = np.maximum(np.concatenate((opp,-opp),axis=2)-25,0)
    return edges,hue


def signature(maps,axis):
    parts = []
    for grid in maps:
        a = grid.mean(axis=axis)
        a = a-np.mean(a,axis=0)
        parts.append(a/max(float(np.linalg.norm(a)),80))
    return np.concatenate(parts,axis=1)


def smooth(x):
    return (x[2:]+2*x[1:-1]+x[:-2])*.25


def transforms(size):
    border = size//10
    x = np.arange(border,size-border)
    offsets = np.arange(-size//12,size//12+1)
    scale = np.arange(92,111,2)
    points = (x-size/2)*scale[:,None,None]/100+size/2+offsets[None,:,None]
    return x, np.rint(points).astype(int).clip(1,size-2)-1, offsets, scale


GRIDS = {n:transforms(n) for n in (120,160)}


def fit(a,b):
    x,indices,offsets,scale = GRIDS[len(a)]
    # Search only small camera translations and changes of scale. No
    # per-region alignment or non-linear warping of the guest.
    target = smooth(b)[x-1]
    source = smooth(a)[indices]
    dots = np.einsum('ij,klij->kl',target,source)
    denom = np.sqrt(np.einsum('klij,klij->kl',source,source))*np.linalg.norm(target)
    scores = dots/np.maximum(denom,1e-6)
    penalty = abs(offsets)[None,:]*.003+abs(scale[:,None]-100)*.002
    i,j = np.unravel_index((scores-penalty).argmax(),scores.shape)
    return x,indices[i,j]+1,round(float(scores[i,j]),3),int(offsets[j]),int(scale[i])


def pool(x):
    h,w,c = x.shape
    return x.reshape(h//4,4,w//4,4,c).mean(axis=(1,3))


def overlap(a,b):
    # The common fraction of the two spatial distributions. Each input
    # has unit mass, so an empty background cannot dominate the score.
    return round(float(np.minimum(a/max(a.sum(),1),b/max(b.sum(),1)).sum()),3)


def geometry(photo,guest):
    a,b = features(photo),features(guest)
    x,px,sx,dx,zx = fit(signature(a,0),signature(b,0))
    y,py,sy,dy,zy = fit(signature(a,1),signature(b,1))
    pairs = [(pool(p[np.ix_(py,px)]),pool(g[np.ix_(y,x)])) for p,g in zip(a,b)]
    edges,colours = pairs
    measurements = {}
    if min(g.sum() for g in edges)>0:
        p,g = distribution(edges)
        first,second = p.sum(axis=2),g.sum(axis=2)
        # Earth mover distance of horizontal and vertical edge projections.
        drift = max(np.abs(np.cumsum(first.sum(axis=i)-second.sum(axis=i))).mean()
                    for i in (0,1))
        residual = np.abs(p-g).sum(axis=2)
        if min(c.sum() for c in colours)>0:
            a,b = distribution(colours)
            residual += np.abs(a-b).sum(axis=2)
        hot = residual.reshape(6,4,8,4).sum(axis=(1,3))
        measurements = dict(photo_bounds=extent(first),guest_bounds=extent(second),
                            drift=round(float(drift)*100,2),
                            hotspot=[int(i) for i in np.unravel_index(hot.argmax(),hot.shape)])
    return dict(**measurements,edge=overlap(*edges),hue=overlap(*colours),correlation=[sx,sy],
                offset=[dx,dy],scale=[zx,zy],
                energy=[[round(float(g.sum())) for g in pair] for pair in pairs])


def broad_ipl(image):
    """Find pulses falling to the right of the narrow IPL sample window."""
    r,g,b = np.asarray(image.convert('RGB').resize((800,600)),dtype=np.int16).transpose(2,0,1)
    blue = ((b-np.maximum(r,g)>45)[:,100:190:5].sum(axis=1)>=10)
    blue[:85] = blue[460:] = False
    blocks = runs(blue,5)
    if len(blocks)!=9 or any(not 16<=a[-1]-a[0]<=25 for a in blocks):
        raise ValueError('missing IPL blocks')
    yellow = (np.minimum(r,g)-b>55)&(abs(r-g)<60)
    result = []
    for block in blocks:
        width = max((len(seg) for row in yellow[block[0]:block[-1]+7,530:780]
                     for seg in runs(row,2)),default=0)
        # Require a full isolated strobe. Long yellow instruction bars can
        # also enter this region on DIV and TRAP probes.
        if 5<=width<22 or width>44:
            raise ValueError('uncertain wide IPL pulse')
        result.append(int(width>=22))
    return result


def extent(mass):
    # Central 80% of edge activity, expressed as a percentage of the
    # common crop. Quantiles reduce sensitivity to isolated noisy pixels.
    result = []
    for axis in (0,1):
        profile = mass.sum(axis=axis)
        cdf = np.cumsum(profile)/profile.sum()
        result.extend(round(100*(int(i)+.5)/len(profile),1)
                      for i in np.searchsorted(cdf,[.1,.9]))
    return result


def distribution(pair):
    return [grid/grid.sum() for grid in pair]


def assess(metrics):
    """Triage only. Similar layouts cannot certify register or timing values."""
    e,h = metrics['edge'],metrics['hue']
    x,y = metrics['correlation']
    (ea,eb),(ca,cb) = metrics['energy']
    if min(ea,eb)<1000 or max(x,y)<.36:
        return 'unresolved'
    if (e>=.80 and h>=.68 and min(x,y)>=.62 and max(x,y)>=.82
            and .45<ea/eb<2.2 and min(ca,cb)>1500 and .35<ca/cb<2.85
            and metrics['drift']<=4):
        return 'similar'
    if e<.56 or (max(ca,cb)>4000 and h<.28) or metrics['drift']>=10:
        return 'divergent'
    return 'inspect'


def compare(photo,guest):
    info = geometry(photo,guest)
    flag = assess(info)
    return dict(kind='registered layout',layout=flag,
                status='review' if flag=='unresolved' else 'measured',**info)


def halt_bands(image):
    """Presence of bright full-width Copper borders, ignoring CRT clipping."""
    x = np.asarray(image.convert('RGB').resize((80,120)))[:,12:68].max(axis=2)
    if np.percentile(x[15:105],95)>135:
        raise ValueError('active interior')
    result = []
    for band in (x[:15],x[-15:]):
        wide = np.percentile(band,15,axis=1)
        marks = runs(wide>185)
        if len(marks)==1 and 3<=len(marks[0])<=10:
            result.append(True)
        elif wide.max()<135:
            result.append(False)
        else:
            raise ValueError('ambiguous border')
    if not any(result):
        raise ValueError('no border')
    return result


def copper_band(image):
    """Identify the dominant chromatic interval in Copper LC tests."""
    x = np.asarray(image.convert('RGB').resize((80,120)),dtype=float)[:,12:68]
    chroma = np.ptp(x,axis=2)
    intervals = runs(np.percentile(chroma,25,axis=1)>70)
    if len(intervals)!=1 or len(intervals[0])<16:
        raise ValueError('unclear colour interval')
    band = intervals[0]
    rgb = x[band]
    norm = (rgb-rgb.min(axis=2,keepdims=True))/np.maximum(chroma[band,:,None],1)
    centre = np.median(norm,axis=(0,1))
    if np.any((centre>.35)&(centre<.65)) or np.percentile(abs(norm-centre),95)>.3:
        raise ValueError('ambiguous band colour')
    return [''.join(c for c,v in zip('RGB',centre) if v>.5),int(band[0]),int(band[-1])]

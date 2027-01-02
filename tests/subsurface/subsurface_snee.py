"""Check paired SNEE energy differences and RGB noise by roughness."""
from pathlib import Path
import sys
import numpy as np
from subsurface_images import display, save_pair


def main(log):
    rows = [line.split() for line in log.read_text().splitlines() if line.startswith("IMAGE ")]
    runs = len(rows)//2
    exposure = float(rows[0][-1])
    assert runs >= 4 and sorted((int(r[1]),int(r[2])) for r in rows)==list(np.ndindex(runs,2))
    times = np.array([np.mean([float(r[3]) for r in rows if int(r[2])==k]) for k in range(2)])
    print("seconds", *times)
    data = np.array([[np.fromfile(log.parent/f"snee-{i}-{j}.bin","<f4").reshape(-1,7)
                      for j in range(2)] for i in range(runs)])
    delta = np.array([np.fromfile(log.parent/f"delta-{i}.bin","<f4").reshape(-1,2,3)
                      for i in range(runs)]) / 32
    assert np.isfinite(data).all() and np.isfinite(delta).all() and data[:,:,:,:6].min()>=0
    # Check sums, so subtracting two large equal signals does not set the tolerance.
    assert np.allclose(data[:,1,:,3:6]+delta[:,:,1],data[:,0,:,3:6]+delta[:,:,0],
                       atol=1e-6,rtol=2e-6)
    save_pair(log.with_suffix(".png"),data,exposure)
    # Compare the same number of 64-spp baseline and 32-spp guided estimates.
    pairs=runs//2
    base64=data[:2*pairs,0,:,:3].reshape(pairs,2,-1,3).mean(axis=1)
    near=np.stack((base64,data[:pairs,1,:,:3]),axis=1)
    save_pair(log.with_name(log.stem+"-budget.png"),near,exposure)
    slot=data[0,0,:,6]
    valid=(slot>=0) & (data[:,:,:,6]==slot).all(axis=(0,1))
    assert set(slot[valid])==set(range(12))
    print("group Y0 Y1 added removed diff SE sd0 sd1 ratio equalTime display0 display1 baseline64 guided32")
    for name,mask in [("all",valid)]+[(f"row{i}",valid & (slot//4==i)) for i in range(3)]+[
            (f"slot{i}",valid & (slot==i)) for i in range(12)]:
        x=data[:,:,mask,:6].astype(float)*exposure
        y=x[:,:,:,3:].mean(axis=2) @ [.2126,.7152,.0722]
        paired=y[:,1]-y[:,0]
        d=delta[:,mask].mean(axis=1,dtype=float)*exposure @ [.2126,.7152,.0722]
        def sd(v):
            return v.var(axis=0,ddof=1).mean(axis=(1,2))**.5
        noise=sd(x[:,:,:,3:])
        ratio=noise[1]/noise[0]
        print(name,*(round(v,6) for v in (*y.mean(axis=0),*d.mean(axis=0),paired.mean(),
              paired.std(ddof=1)/runs**.5,*noise,ratio,ratio*np.sqrt(times[1]/times[0]),
              *sd(255*display(x[:,:,:,:3])),
              *sd(255*display(near[:,:,mask].astype(float)*exposure)))))


if __name__=="__main__":
    main(Path(sys.argv[1]))

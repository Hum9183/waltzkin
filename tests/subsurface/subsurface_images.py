"""Summarize paired --sss-images runs. Requires NumPy."""
from pathlib import Path
import argparse
import struct
import zlib
import numpy as np


def display(x):
    excess = np.maximum(x - .8, 0)
    x = np.minimum(x, .8) + .2 * excess / (excess + .2)
    return np.where(x < .0031308, 12.92*x, 1.055*x**(1/2.4)-.055)


def save_pair(path, images, exposure):
    size = int(np.sqrt(images.shape[2]))
    pair = np.hstack(images[..., :3].mean(axis=0).reshape(2, size, size, 3))
    save_rgb(path, pair, exposure)


def save_rgb(path, linear, exposure):
    height, width, channels = linear.shape
    assert channels == 3
    pixels = np.rint(display(linear * exposure) * 255).astype(np.uint8)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data)))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    scanlines = b"".join(b"\0" + row.tobytes() for row in pixels)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(scanlines)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("log", type=Path)
    parser.add_argument("--prefix", default="walk")
    args = parser.parse_args()
    rows = [line.split()[1:] for line in args.log.read_text().splitlines() if line.startswith("IMAGE ")]
    times = np.array(sorted(list(map(float, row)) for row in rows))
    runs = len(times)//2
    assert runs >= 2 and np.array_equal(times[:, :2], list(np.ndindex(runs, 2)))
    seconds = times[:, 2].reshape(runs,2).mean(axis=0)
    print("seconds", *seconds)
    images = np.array([[np.fromfile(args.log.parent/f"{args.prefix}-{i}-{j}.bin", "<f4").reshape(-1,7)
                       for j in range(2)] for i in range(runs)])
    assert np.isfinite(images).all() and images[:,:,:,:6].min() >= 0
    save_pair(args.log.with_suffix(".png"), images, times[0,3])
    slots = images[0,0,:,6]
    valid = (slots >= 0) & (images[:,:,:,6] == slots).all(axis=(0,1))
    assert set(slots[valid]) == set(range(12))
    for label, start in (("Beauty",0),("SSS",3)):
        x = images[:,:,valid,start:start+3].astype(float)*times[0,3]
        for space, rgb in (("linear",x),("display",display(x)*255)):
            var = rgb.var(axis=0,ddof=1)
            lum = rgb.mean(axis=0) @ [.2126,.7152,.0722]
            for name,mask in [("all",valid),("marble",slots%4==0),("apple",slots%4==1),
                              ("potato",slots%4==2),("skin",slots%4==3)] + [
                                  (str(k),slots==k) for k in range(12)]:
                use = mask[valid]
                sd = var[:,use].mean(axis=(1,2))**.5
                y = lum[:,use].mean(axis=1)
                ratio = sd[1]/sd[0]
                print(label,space,name,use.sum(),*(round(v,6) for v in
                    (*sd,ratio,ratio*(seconds[1]/seconds[0])**.5,*y,100*(y[1]/y[0]-1))))


if __name__ == "__main__":
    main()

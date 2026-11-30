#!/usr/bin/env python3
"""Optional Depth Anything V2 Small guidance, executed only on the CPU.

This is relative monocular depth, not a metric scan or a spline reconstruction.
Weights are optional, external, and pinned. No downloaded Python/model code runs.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import time

import numpy as np
from PIL import Image, ImageOps

MODEL_ID = 'onnx-community/depth-anything-v2-small'
REVISION = '4472b7362082ad9968fee890ca0f1e5aca36b93d'


def prepare(image, config):
    width, height = image.size
    target = config.get('size', {'height': 518, 'width': 518})
    sx, sy = target['width'] / width, target['height'] / height
    # DPT minimal aspect-preserving resize: choose the scale closest to 1.
    scale = sx if abs(1 - sx) < abs(1 - sy) else sy
    multiple = config.get('ensure_multiple_of', 14)
    size = (max(multiple, round(width * scale / multiple) * multiple),
            max(multiple, round(height * scale / multiple) * multiple))
    pixels = np.asarray(image.resize(size, Image.Resampling.BICUBIC), np.float32)
    pixels *= config.get('rescale_factor', 1 / 255)
    pixels = (pixels - np.asarray(config['image_mean'], np.float32)) / np.asarray(config['image_std'], np.float32)
    return np.ascontiguousarray(pixels.transpose(2, 0, 1)[None]), size


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--out', required=True, type=Path, help='Output prefix for .npy, .png and .json')
    parser.add_argument('--model', type=Path, help='Local model.onnx (otherwise use the pinned HF cache)')
    parser.add_argument('--config', type=Path, help='Local preprocessor_config.json, required with --model')
    parser.add_argument('--download', action='store_true', help='Allow downloading the pinned public weights')
    parser.add_argument('--threads', type=int, default=3)
    args = parser.parse_args(argv)
    try:
        import onnxruntime as ort
    except ImportError as error:
        parser.error('Optional depth dependencies missing: pip install -r tools/ai-modeller/requirements-depth.txt')
    if args.threads < 1:
        parser.error('--threads must be positive')
    if args.model:
        if not args.config:
            parser.error('--model requires --config')
        model, config_path = args.model, args.config
    else:
        try:
            from huggingface_hub import hf_hub_download
            config_path = Path(hf_hub_download(MODEL_ID, 'preprocessor_config.json', revision=REVISION, local_files_only=not args.download))
            model = Path(hf_hub_download(MODEL_ID, 'onnx/model.onnx', revision=REVISION, local_files_only=not args.download))
        except Exception as error:
            parser.error(f'Weights unavailable; use --download or --model/--config. {error}')
    config = json.loads(config_path.read_text())
    image = ImageOps.exif_transpose(Image.open(args.image)).convert('RGB')
    batch, size = prepare(image, config)
    options = ort.SessionOptions()
    options.intra_op_num_threads = args.threads
    options.inter_op_num_threads = 1
    started = time.perf_counter()
    session = ort.InferenceSession(str(model), options, providers=['CPUExecutionProvider'])
    loaded = time.perf_counter()
    if session.get_providers() != ['CPUExecutionProvider']:
        raise RuntimeError('Depth guidance must use CPUExecutionProvider exclusively')
    prediction = np.asarray(session.run(None, {session.get_inputs()[0].name: batch})[0]).squeeze()
    finished = time.perf_counter()
    if prediction.ndim != 2 or not np.isfinite(prediction).all():
        raise RuntimeError('Invalid depth output')
    depth = np.asarray(Image.fromarray(prediction.astype(np.float32)).resize(image.size, Image.Resampling.BICUBIC), np.float32)
    low, high = map(float, np.percentile(depth, [1, 99]))
    view = np.clip((depth - low) / max(high - low, np.finfo(np.float32).eps), 0, 1)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    np.save(str(args.out) + '.npy', depth)
    Image.fromarray(np.rint(view * 255).astype(np.uint8)).save(str(args.out) + '.png')
    digest = hashlib.sha256()
    with model.open('rb') as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(chunk)
    report = {'model': MODEL_ID if not args.model else str(model), 'revision': REVISION if not args.model else None,
              'weightsSHA256': digest.hexdigest(), 'provider': session.get_providers(), 'threads': args.threads,
              'image': str(args.image.resolve()), 'originalSize': list(image.size), 'inferenceSize': list(size),
              'loadSeconds': loaded - started, 'inferenceSeconds': finished - loaded,
              'range': [float(depth.min()), float(depth.max())], 'displayPercentiles': [low, high],
              'units': 'relative model output, not millimetres',
              'limitation': 'Single-view guidance. No camera calibration, confidence estimate, multiview fusion or cage fitting is implied.'}
    Path(str(args.out) + '.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()

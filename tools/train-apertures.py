# Fit shared image-feature rules while reserving spatial regions and complete fixture textures for validation.
import argparse
import hashlib
import json
from pathlib import Path

import lightgbm as lgb
import numpy as np
from scipy.ndimage import maximum_filter, minimum_filter


# Name the logical source-only columns in the same order as the native GPU accessor.
def descriptor_names():
    names = [
        "red", "green", "blue", "relief", "normal_variance", "hint", "glow",
        "environment", "material", "color_variance", "diffuse_alpha", "normal_alpha",
        "normal_magnitude", "previous_glass", "has_normal", "has_glow", "has_environment",
        "has_material", "pigment_red", "pigment_green", "pigment_blue", "matte_distance",
        "relative_height", "oriented_diffuse_alpha", "oriented_normal_alpha", "source_stroke",
        "light", "normal_z",
    ]
    statistics = ["red", "green", "blue", "contrast", "coherent_normal", "normal_variation",
                  "hint", "glow", "previous_glass", "normal_alpha", "curvature", "relative_light", "diffuse_alpha"]
    for radius in (1, 4, 128):
        names.extend(f"radius_{radius}_{name}" for name in statistics)
    for offset in ("left_1", "right_1", "up_1", "down_1", "left_3", "right_3", "up_3", "down_3"):
        names.extend(f"{offset}_{name}" for name in (
            "red", "green", "blue", "normal_x", "normal_y", "diffuse_alpha", "normal_alpha", "previous_glass"))
    return names


# Expand on-demand neighbor reads exactly as the native shader does, without adding coordinates as features.
def read_features(material):
    file = Path(material["features"])
    header = tuple(np.fromfile(file, dtype="<u4", count=4))
    width, height = material["width"], material["height"]
    if header != (width, height, 72, 1) or file.stat().st_size != 16 + width * height * 72:
        raise ValueError(f"Invalid native material features: {file}")
    stored = np.memmap(file, mode="r", dtype=np.uint8, offset=16, shape=(height, width, 72))
    logical = np.empty((height, width, 131), dtype=np.uint8)
    logical[:, :, :67] = stored[:, :, :67]
    channels = [0, 1, 2, 67, 68, 10, 11, 13]
    for position, (dx, dy) in enumerate(((-1, 0), (1, 0), (0, -1), (0, 1), (-3, 0), (3, 0), (0, -3), (0, 3))):
        rows = np.clip(np.arange(height) + dy, 0, height - 1)
        columns = np.clip(np.arange(width) + dx, 0, width - 1)
        logical[:, :, 67 + position * 8:75 + position * 8] = stored[rows[:, None, None], columns[None, :, None], channels]
    return logical.reshape(-1, 131)


# Reserve whole spatial tiles and a surrounding guard band without exposing coordinates to the model.
def spatial_split(material):
    width, height = material["width"], material["height"]
    columns, rows = (width + 127) // 128, (height + 127) // 128
    seed = int(material["hash"][:8], 16)
    random = np.random.default_rng(seed)
    tiles = random.permutation(columns * rows)[:max(1, (columns * rows + 4) // 5)]
    yy, xx = np.indices((height, width))
    holdout = np.isin((yy // 128) * columns + xx // 128, tiles)
    training = ~maximum_filter(holdout, size=65, mode="constant", cval=False)
    return training.ravel(), holdout.ravel(), tiles.tolist()


# Sample both materials and rare panes evenly within the permitted training regions.
def training_indices(labels, allowed, random, maximum):
    positive = np.flatnonzero(allowed & labels)
    negative = np.flatnonzero(allowed & ~labels)
    if not len(positive) or not len(negative):
        candidates = positive if len(positive) else negative
        return random.choice(candidates, min(maximum, len(candidates)), replace=False)
    quota = maximum // 2
    return np.concatenate([
        random.choice(positive, min(quota, len(positive)), replace=False),
        random.choice(negative, min(quota, len(negative)), replace=False),
    ])


# Score glass overlap or opaque agreement without letting an all-white mask satisfy coverage.
def coverage_metrics(expected, predicted):
    intersection = int(np.count_nonzero(expected & predicted))
    false_glass = int(np.count_nonzero(~expected & predicted))
    missed_glass = int(np.count_nonzero(expected & ~predicted))
    positive = intersection + missed_glass
    union = intersection + false_glass + missed_glass
    return {
        "coverage": intersection / union if positive else 1 - false_glass / len(expected),
        "iou": intersection / union if union else 1.0,
        "precision": intersection / (intersection + false_glass) if intersection + false_glass else 1.0,
        "recall": intersection / positive if positive else 1.0,
        "falseGlass": false_glass,
        "missedGlass": missed_glass,
    }


# Fit only shipped training tiles, then evaluate every material variant and untouched fixture texture.
def train(arguments):
    manifest = json.loads(Path(arguments.manifest).read_text(encoding="utf-8"))
    materials = manifest["variants"]
    directory = Path(arguments.output)
    directory.mkdir(parents=True, exist_ok=True)
    random = np.random.default_rng(1729)
    train_x, train_y, validation_x, validation_y, splits = [], [], [], [], []
    for material in materials:
        if material["kind"] != "shipped":
            continue
        features = read_features(material)
        labels = np.fromfile(material["expected"], dtype=np.uint8) != 0
        allowed, held_out, tiles = spatial_split(material)
        variant_count = sum(item["hash"] == material["hash"] and item["kind"] == "shipped"
                            for item in materials)
        maximum = max(1000, arguments.samples // variant_count)
        shape = (material["height"], material["width"])
        boundary = maximum_filter(labels.reshape(shape), size=3) != minimum_filter(labels.reshape(shape), size=3)
        band = maximum_filter(boundary, size=9).ravel()
        indices = np.unique(np.concatenate([
            training_indices(labels, allowed, random, maximum // 2),
            training_indices(labels, allowed & band, random, maximum // 2),
        ]))
        validation = np.flatnonzero(held_out)
        validation = random.choice(validation, min(10000, len(validation)), replace=False)
        train_x.append(np.array(features[indices], copy=True))
        train_y.append(labels[indices])
        validation_x.append(np.array(features[validation], copy=True))
        validation_y.append(labels[validation])
        splits.append({"texture": material["texture"], "hash": material["hash"], "variant": material["index"],
                       "heldOutTiles": tiles, "tileSize": 128, "guard": 32,
                       "trainingSamples": len(indices), "heldOutPixels": int(held_out.sum())})
        print("sampled", material["texture"], len(indices), flush=True)
    names = descriptor_names()
    x = np.concatenate(train_x)
    y = np.concatenate(train_y)
    valid_x = np.concatenate(validation_x)
    valid_y = np.concatenate(validation_y)
    del train_x, train_y, validation_x, validation_y
    parameters = {
        "objective": "binary", "metric": "binary_logloss", "learning_rate": .08,
        "num_leaves": arguments.leaves, "max_depth": arguments.depth, "min_data_in_leaf": 40,
        "feature_fraction": .9, "lambda_l2": .2, "max_bin": 255,
        "num_threads": 8, "seed": 1729, "deterministic": True, "force_col_wise": True,
        "verbosity": -1,
    }
    training = lgb.Dataset(x, label=y, feature_name=names)
    validation = lgb.Dataset(valid_x, label=valid_y, reference=training, feature_name=names)
    booster = lgb.train(parameters, training, num_boost_round=arguments.trees,
                        valid_sets=[validation], valid_names=["held_out_regions"],
                        callbacks=[lgb.log_evaluation(16)])
    booster.save_model(str(directory / "model.txt"))
    (directory / "model.json").write_text(json.dumps(booster.dump_model()), encoding="utf-8")
    (directory / "split-manifest.json").write_text(json.dumps({
        "descriptorSourceSHA256": manifest["descriptorSourceSHA256"],
        "referenceMasks": [{"texture": material["texture"], "hash": material["hash"],
                            "maskSHA256": hashlib.sha256(Path(material["expected"]).read_bytes()).hexdigest()}
                           for material in materials if material["index"] == 0],
        "featureNames": names, "parameters": parameters, "splits": splits,
        "heldOutTextures": [m["texture"] for m in materials if m["kind"] == "fixture"],
    }, indent=2), encoding="utf-8")
    del x, y, valid_x, valid_y, training, validation
    results = []
    for material in materials:
        features = read_features(material)
        expected = np.fromfile(material["expected"], dtype=np.uint8) != 0
        probability = booster.predict(features, num_threads=8)
        mask = probability >= .5
        stem = f'{material["kind"]}-{material["hash"]}-{material["index"]}'
        output = directory / f"{stem}.mask"
        (mask.astype(np.uint8) * 255).tofile(output)
        probability.astype("<f4").tofile(directory / f"{stem}.probability")
        result = {"texture": material["texture"], "hash": material["hash"],
                  "kind": material["kind"], "index": material["index"], "output": str(output.resolve()),
                  **coverage_metrics(expected, mask)}
        if material["kind"] == "shipped":
            _, held_out, _ = spatial_split(material)
            result["heldOutRegions"] = coverage_metrics(expected[held_out], mask[held_out])
        else:
            result["heldOutTexture"] = True
        results.append(result)
        print(material["texture"], material["index"], f'{result["coverage"]:.4f}',
              f'holdout={result.get("heldOutRegions", {}).get("coverage", result["coverage"]):.4f}', flush=True)
        (directory / "report.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    importance = sorted(zip(names, booster.feature_importance(importance_type="gain")), key=lambda pair: -pair[1])
    (directory / "importance.json").write_text(json.dumps(importance, indent=2), encoding="utf-8")


# Keep paths explicit so the offline trainer never scans or changes an installed game.
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--manifest", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--samples", type=int, default=120000)
    parser.add_argument("--trees", type=int, default=512)
    parser.add_argument("--leaves", type=int, default=95)
    parser.add_argument("--depth", type=int, default=10)
    train(parser.parse_args())


if __name__ == "__main__":
    main()

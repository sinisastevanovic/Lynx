# Turns the trees of a Megascans pack, exported from Unreal Engine as FBX files with their textures,
# into glTFs the engine loads. Run by Blender, without its window:
#
#   blender --background --factory-startup --python tools/convert-megascans-tree.py -- \
#       --fbx <folder of SM_BlackAlder_*.FBX, or one of them> --textures <.../Game/BlackAlder/Textures> \
#       --output <folder> --name black_alder
#
# What it does, and why:
# - The trees of a pack, old and young, are made of the same few materials. Their textures are
#   converted once, under the pack's name, and every tree's glTF names those. A tree is named after
#   its file: SM_BlackAlder_Forest_03.FBX becomes black_alder_forest_03.gltf.
# - The FBX holds every level of detail Unreal has. LOD0 is the coarse stand-in Unreal keeps next to
#   its Nanite mesh, LOD1 the finest real one: that one is taken, and the engine makes its own levels.
# - Unreal works in centimetres with Z up. The mesh comes out in metres with Y up, standing on its origin.
# - The vertex colours hold how a vertex moves in the wind and how deep it sits in the crown, as plain
#   numbers. Blender takes bytes for colours and would bend them through the sRGB curve on the way
#   out, so they are copied into a colour attribute of floats first.
# - An export from Unreal names no textures. They are found by the names of the material slots.
# - The textures are 8K. They are made smaller, and repacked the way glTF and the engine read them:
#     colour:  the albedo, with the opacity as its alpha where the material is cut out
#     normal:  green turned around, from DirectX's convention to OpenGL's
#     arm:     occlusion in red (white where there is none), roughness in green, no metal in blue,
#              and for leaves, in the alpha, how much light passes through
#   Megascans packs its masks as opacity, roughness, translucency for leaves and as occlusion,
#   roughness, displacement for bark.
# - The second texture coordinates stay: they say which branch a vertex belongs to, for Unreal's
#   pivot painter wind, should the engine come to use it.
import argparse
import json
import os
import re
import sys

import bpy
import numpy as np

parser = argparse.ArgumentParser()
parser.add_argument("--fbx", required=True, help="An FBX file, or a folder of them")
parser.add_argument("--textures", required=True)
parser.add_argument("--output", required=True)
parser.add_argument("--name", required=True, help="The pack's name, which its textures are called by")
parser.add_argument("--lod", default="LOD1")
parser.add_argument("--leaf-size", type=int, default=4096)
parser.add_argument("--bark-size", type=int, default=2048)
parser.add_argument("--season", default="Summer")

# How smooth leaves and twigs are, as factors on the roughness in the mask. They are numbers of the
# tree's material in Unreal ("Roughness Strength Leaves" and "Roughness Strength Branches" of its
# material instance), not of the texture, so they are worked into the picture here.
parser.add_argument("--leaf-roughness", type=float, default=0.3)
parser.add_argument("--twig-roughness", type=float, default=0.9)

# How bright the moss and stubs that sit on the bark are, as a factor on their colour after their
# own occlusion has darkened it (see decoration_colour). One is what the numbers of Unreal's material
# make of them, which leaves them 1.6 times as light as the black alder's trunk: 0.6 brings them to it.
parser.add_argument("--decoration-brightness", type=float, default=0.6)
args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])

os.makedirs(os.path.join(args.output, "textures"), exist_ok=True)


# The material slots of a Megascans tree, by what their names end in: where the textures lie, what
# they are called, whether the material is cut out, and how large its textures are kept.
def material_kind(slot_name):
    lowered = slot_name.lower()
    if "twosided" in lowered:
        return {"folder": "TwoSided/" + args.season, "stem": "TwoSided_" + args.season, "cut_out": True, "lets_light_through": True, "size": args.leaf_size, "key": "leaves"}
    if "decoration" in lowered:
        return {"folder": "Decoration", "stem": "Decoration", "cut_out": True, "lets_light_through": False, "size": args.bark_size, "key": "decoration"}
    if "tileable" in lowered:
        return {"folder": "Tileable", "stem": "Tileable", "cut_out": False, "lets_light_through": False, "size": args.bark_size, "key": "branches"}
    if "trunk" in lowered:
        # A pack has a bark or two for its thick trunks.
        number = lowered.split("trunk_")[-1][:2] if "trunk_" in lowered else "01"
        return {"folder": "Trunk/Trunk_" + number, "stem": "Trunk_" + number, "cut_out": False, "lets_light_through": False, "size": args.bark_size, "key": "trunk_" + number}
    return None


def find_texture(folder, stem, what):
    directory = os.path.join(args.textures, folder)
    for file in os.listdir(directory):
        if file.lower().endswith(("_" + what + ".png").lower()) and stem.lower() in file.lower():
            return os.path.join(directory, file)
    raise FileNotFoundError(what + " of " + stem + " in " + directory)


def read_pixels(path, size):
    image = bpy.data.images.load(path)
    image.scale(size, size)
    pixels = np.empty(size * size * 4, dtype=np.float32)
    image.pixels.foreach_get(pixels)
    bpy.data.images.remove(image)
    return pixels.reshape(-1, 4)


def write_pixels(pixels, size, path, has_alpha):
    image = bpy.data.images.new("out", size, size, alpha=has_alpha)
    image.pixels.foreach_set(np.ascontiguousarray(pixels, dtype=np.float32).ravel())
    image.filepath_raw = path
    image.file_format = "PNG" if has_alpha else "JPEG"
    image.save()
    bpy.data.images.remove(image)


def to_light(stored):
    return np.where(stored <= 0.04045, stored / 12.92, np.power((stored + 0.055) / 1.055, 2.4))


def to_stored(light):
    light = np.clip(light, 0.0, 1.0)
    return np.where(light <= 0.0031308, light * 12.92, 1.055 * np.power(light, 1.0 / 2.4) - 0.055)


# The colour of the moss and stubs that sit on the bark. Their albedo picture alone is much lighter
# than the bark they sit on, and they stand out as pale patches. The tree's material in Unreal
# multiplies it by 1.35 times their occlusion (MF_BarkDetailer, handed the occlusion twice, at
# their "Bark Detail Amount" of one), which darkens them where they lie deep. The engine has no
# material that could, so it is worked into the picture, as light and not as the stored numbers.
# The bark itself is left as it is: darkened the same way, it only moved away from them again.
def decoration_colour(albedo, occlusion):
    light = to_light(albedo[:, :3]) * (1.35 * occlusion * args.decoration_brightness)[:, None]
    return to_stored(light)


def convert_textures(kind):
    size = kind["size"]
    base = args.name + "_" + kind["key"]
    files = {}

    albedo = read_pixels(find_texture(kind["folder"], kind["stem"], "Albedo"), size)
    mask = read_pixels(find_texture(kind["folder"], kind["stem"], "Mask"), size)

    colour = albedo.copy()
    if kind["key"] == "decoration":
        colour[:, :3] = decoration_colour(albedo, mask[:, 2])
    colour[:, 3] = mask[:, 0] if kind["cut_out"] else 1.0

    # Only where the picture shows: what is cut out has any colour.
    shown = colour[:, 3] > 0.3333
    print(f"CONVERT colour of {kind['key']}, as light where it shows: {to_light(albedo[shown, :3]).mean():.3f} in the albedo, {to_light(colour[shown, :3]).mean():.3f} written")
    files["colour"] = "textures/" + base + ("_colour.png" if kind["cut_out"] else "_colour.jpg")
    write_pixels(colour, size, os.path.join(args.output, files["colour"]), kind["cut_out"])

    # Megascans packs three masks into one picture, and which three depends on the material:
    #   leaves:      opacity, roughness, how much light passes through
    #   decoration:  opacity, roughness, occlusion (the moss and stubs that sit on the bark)
    #   bark:        occlusion, roughness, displacement
    # Occlusion goes into red and what passes through into the alpha: none through anything but a
    # leaf, and none through the twig a leaf hangs on, which is on the same picture.
    arm = np.ones_like(mask)
    arm[:, 1] = mask[:, 1]
    arm[:, 2] = 0.0
    if kind["lets_light_through"]:
        arm[:, 0] = 1.0
        arm[:, 3] = mask[:, 2]

        # A leaf is told from a twig as Unreal's material does it (MF_GenerateBranchMask).
        is_leaf = np.clip(np.power(mask[:, 2], 5.0) * 25000.0, 0.0, 1.0)
        arm[:, 1] *= args.twig_roughness + (args.leaf_roughness - args.twig_roughness) * is_leaf
    else:
        arm[:, 0] = mask[:, 2] if kind["cut_out"] else mask[:, 0]
        arm[:, 3] = 0.0 if kind["cut_out"] else 1.0
    files["arm"] = "textures/" + base + ("_arm.png" if kind["cut_out"] else "_arm.jpg")
    write_pixels(arm, size, os.path.join(args.output, files["arm"]), kind["cut_out"])

    normal = read_pixels(find_texture(kind["folder"], kind["stem"], "Normal"), size)
    normal[:, 1] = 1.0 - normal[:, 1]
    normal[:, 3] = 1.0
    files["normal"] = "textures/" + base + "_nor_gl.jpg"
    write_pixels(normal, size, os.path.join(args.output, files["normal"]), False)
    return files


# SM_BlackAlder_Forest_03.FBX is black_alder_forest_03.
def tree_name(fbx_path):
    stem = os.path.splitext(os.path.basename(fbx_path))[0]
    stem = stem[3:] if stem.upper().startswith("SM_") else stem
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", stem).lower()


# The textures of the materials converted so far, by their kind's key: shared by every tree.
converted = {}


def convert_tree(fbx_path):
    name = tree_name(fbx_path)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.fbx(filepath=fbx_path)
    tree = next((o for o in bpy.data.objects if o.type == "MESH" and o.name.endswith("_" + args.lod)), None)
    if tree is None:
        raise SystemExit("No mesh ending in _" + args.lod + " in " + fbx_path)

    bpy.ops.object.select_all(action="DESELECT")
    tree.select_set(True)
    bpy.context.view_layer.objects.active = tree
    bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    for other in [o for o in bpy.data.objects if o is not tree]:
        bpy.data.objects.remove(other)

    mesh = tree.data
    if mesh.color_attributes:
        source = mesh.color_attributes[0]
        count = len(source.data)
        raw = np.empty(count * 4, dtype=np.float32)
        source.data.foreach_get("color_srgb" if source.data_type == "BYTE_COLOR" else "color", raw)
        source_domain = source.domain
        mesh.color_attributes.remove(source)
        plain = mesh.color_attributes.new("Col", "FLOAT_COLOR", source_domain)
        plain.data.foreach_set("color", raw)
        mesh.color_attributes.active_color = plain
        mesh.color_attributes.render_color_index = 0
        raw = raw.reshape(-1, 4)
        print("CONVERT vertex colours, as stored: " + ", ".join(f"{n} {raw[:, i].min():.2f} to {raw[:, i].max():.2f} (mean {raw[:, i].mean():.2f})" for i, n in enumerate("RGBA")))

    for layer in [u for u in mesh.uv_layers if "lightmap" in u.name.lower()]:
        mesh.uv_layers.remove(layer)

    size = tree.dimensions
    print(f"CONVERT {tree.name}: {len(mesh.polygons)} polygons, {size.x:.2f} by {size.y:.2f} by {size.z:.2f} units, Z up before the export")

    slots = [slot.material.name for slot in tree.material_slots]
    gltf_path = os.path.join(args.output, name + ".gltf")
    bpy.ops.export_scene.gltf(filepath=gltf_path, export_format="GLTF_SEPARATE", use_selection=True, export_yup=True,
        export_materials="PLACEHOLDER", export_vertex_color="ACTIVE", export_all_vertex_colors=True,
        export_normals=True, export_tangents=False, export_texcoords=True, export_apply=True, export_animations=False)

    # The materials, written by hand: the exporter knows none of the textures.
    with open(gltf_path, encoding="utf-8") as file:
        gltf = json.load(file)

    # Asked for placeholders, the exporter cuts the mesh up by material slot, in the slots' order, and
    # writes no materials at all. So the submeshes get theirs here, by that order.
    primitives = gltf["meshes"][0]["primitives"]
    if len(primitives) != len(slots):
        raise SystemExit(f"{name} has {len(slots)} material slots and came out as {len(primitives)} submeshes: one of them has no triangles.")
    gltf["materials"] = [{"name": slot} for slot in slots]
    for index, primitive in enumerate(primitives):
        primitive["material"] = index

        # They are no colours. Under a name of its own, nothing takes them for colours, and the engine
        # knows what they are without having to be told (WindVertex in StaticMesh.h).
        if "COLOR_0" in primitive["attributes"]:
            primitive["attributes"]["_WIND"] = primitive["attributes"].pop("COLOR_0")

    gltf["samplers"] = [{"magFilter": 9729, "minFilter": 9987}]
    gltf["images"] = []
    gltf["textures"] = []

    def add_texture(uri):
        gltf["images"].append({"uri": uri, "mimeType": "image/png" if uri.endswith(".png") else "image/jpeg"})
        gltf["textures"].append({"sampler": 0, "source": len(gltf["images"]) - 1})
        return {"index": len(gltf["textures"]) - 1}

    for material in gltf["materials"]:
        kind = material_kind(material["name"])
        if kind is None:
            print("CONVERT no textures known for material " + material["name"])
            continue
        if kind["key"] not in converted:
            print("CONVERT textures of " + kind["key"] + " at " + str(kind["size"]))
            converted[kind["key"]] = convert_textures(kind)
        files = converted[kind["key"]]

        # The same name in every tree: it is the same material.
        material["name"] = args.name + "_" + kind["key"]
        material["pbrMetallicRoughness"] = {
            "baseColorTexture": add_texture(files["colour"]),
            "metallicRoughnessTexture": add_texture(files["arm"]),
            "metallicFactor": 0.0,
        }
        material["normalTexture"] = add_texture(files["normal"])
        if not kind["lets_light_through"]:
            # Bark and what sits on it have their occlusion in the arm picture's red, which glTF names
            # as a picture of its own.
            material["occlusionTexture"] = {"index": material["pbrMetallicRoughness"]["metallicRoughnessTexture"]["index"], "strength": 1.0}
        material["doubleSided"] = kind["cut_out"]
        if kind["cut_out"]:
            # Where Unreal cuts these materials (MA_Foliage, opacity mask clip value).
            material["alphaMode"] = "MASK"
            material["alphaCutoff"] = 0.3333

    with open(gltf_path, "w", encoding="utf-8") as file:
        json.dump(gltf, file, indent=1)

    attributes = primitives[0]["attributes"]
    print("CONVERT wrote " + gltf_path + " with " + str(len(primitives)) + " submeshes, attributes " + ", ".join(sorted(attributes)))


if os.path.isdir(args.fbx):
    trees = sorted(os.path.join(args.fbx, file) for file in os.listdir(args.fbx) if file.lower().endswith(".fbx"))
else:
    trees = [args.fbx]
for path in trees:
    convert_tree(path)
print("CONVERT " + str(len(trees)) + " trees, textures of " + ", ".join(sorted(converted)))

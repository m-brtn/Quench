"""Blender -b --factory-startup -P tools/assets/make_demo_cay.py
Or open the saved .blend, sculpt vertically without remeshing, and run with -- bake.
The game and buoyancy share a compact grid in two-millimetre steps. Blender Y points north.
"""
import math
import struct
import sys
from pathlib import Path

import bmesh
import bpy
from mathutils import Vector, noise
from mathutils.bvhtree import BVHTree

root = Path(__file__).resolve().parents[2]
width, rows = 449, 353


def ramp(a, b, x):
    t = min(1, max(0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def elevation(x, z):
    def n(scale):
        return noise.noise(Vector((x / scale, z / scale, 2.67)), noise_basis='PERLIN_NEW')

    # A broken limestone spur protects a low sand hook from the prevailing swell.
    rock = 1 - math.hypot((x + 25) / 15, (z - 3 + .24 * (x + 25)) / 16)
    ridge = 1 - math.hypot((x - 3) / 34, (z - 10 + .012 * x*x) / 14)
    hook = 1 - math.hypot((x - 31) / 17, (z + 4 + .85 * (x - 31)) / 8)
    reef = max(rock, ridge, hook)
    rough = n(5) * .54 + n(1.9) * .19 + n(.84) * .065
    spur = min(6.6, rock * 12) + rough * 2.4 + n(10) * 1.65
    dune = min(3.9, ridge * 5.2) + n(12) * 1.55 + rough
    spit = min(1.65, hook * 2.25) + .42 * rough
    h = max(spur, dune, spit, min(-.75, reef * 3.8) + .45 * n(8))
    # A shallow berm fans out on the leeward side. Scour small channels
    # across it, leaving the steep edge of the limestone spur intact.
    strand = ramp(-21, -9, x) * (1 - ramp(2, 14, z))
    fan = .62 * math.exp(-((h + .13) / 1.53)**2)
    h = h * (1 - fan * strand) + strand * (.063 * n(1.48) + .11 * n(3.41))
    # Cut a bench for the light tower. Join the seabed at the grid rim.
    h = 6.35 + (h - 6.35) * ramp(4.4, 7.7, math.hypot(x + 25, z - 3))
    # Fringing reef. Let the shelf roll off beyond the broken outer crest.
    # A south-facing cut keeps deep water at the entrance mark.
    u, v = x + 5.4 * n(17), z + 6.7 * n(13)
    r = math.hypot((u - 3) / 70, (v + .14 * u) / 49)
    channel = math.exp(-((u + 12 - .17 * v) / 10) ** 2) * ramp(-7, -34, v)
    crest = math.exp(-((r - .81) / .16) ** 2) * ramp(-.38, .24, n(11) + .45 * n(4))
    shoal = -3.1 + 1.85 * crest + .93 * n(9) + .46 * n(3.1) - 4.7 * channel
    # Two drowned saddles, a detached bank and a gradual apron. The
    # last rows are below the optical range of even the clearest sea.
    deep = math.exp(-((u - 20 + .22*v) / 13)**2) * ramp(10, 36, v)
    bank = math.hypot((u + 58) / 19, (v + 20) / 11)
    slope = min(r + .17*deep + .17*channel, .67 + .31*bank)
    drop = 11 * ramp(.62, 1.22, slope + .048*n(6)) + 48 * ramp(.98, 1.58, slope)
    bottom = max(h, shoal) - drop
    bottom += min(3.2, drop*.29)*n(9)
    return -62 + (max(bottom, -62) + 62) * ramp(0, 9, min(112 - abs(x), 88 - abs(z)))


def point(i):
    return i % width / 2 - 112, 88 - (i // width) / 2


assets = root / 'examples/demo/assets_src/cay'

def scan_material(name, scale):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    link = mat.node_tree.links.new
    geom = nodes.new('ShaderNodeNewGeometry')
    geom.location = (-1200, 0)
    mapping = nodes.new('ShaderNodeVectorMath')
    mapping.operation = 'SCALE'
    mapping.inputs['Scale'].default_value = scale
    mapping.location = (-940, 0)
    link(geom.outputs['Position'], mapping.inputs[0])
    shader = nodes.get('Principled BSDF')
    channels = ['diff', 'nor_gl']
    if name == 'rock_face_03':
        channels.append('arm')
    for j, ch in enumerate(channels):
        tex = nodes.new('ShaderNodeTexImage')
        resolution = '2k' if ch == 'arm' else '4k'
        tex.image = bpy.data.images.load(str(assets / f'{name}_{ch}_{resolution}.jpg'))
        tex.image.pack()
        tex.location = (-690, 130 - j * 370)
        tex.projection = 'BOX'
        tex.projection_blend = .28
        link(mapping.outputs[0], tex.inputs[0])
        if ch == 'diff':
            link(tex.outputs[0], shader.inputs['Base Color'])
        elif ch == 'arm':
            tex.image.colorspace_settings.name = 'Non-Color'
            channels_node = nodes.new('ShaderNodeSeparateColor')
            channels_node.location = (-340, -610)
            link(tex.outputs[0], channels_node.inputs[0])
            link(channels_node.outputs['Green'], shader.inputs['Roughness'])
        else:
            tex.image.colorspace_settings.name = 'Non-Color'
            normal = nodes.new('ShaderNodeNormalMap')
            normal.location = (-340, -240)
            link(tex.outputs[0], normal.inputs['Color'])
            link(normal.outputs[0], shader.inputs['Normal'])
    return mat


def limestone():
    import random
    rng = random.Random(4809)
    collection = bpy.data.collections.new('Limestone')
    bpy.context.scene.collection.children.link(collection)
    stones = []
    # Each bedding plane shares the same dip. Clip the mass against fracture
    # planes before cutting cracks, eroded ledges and tide pits into its sides.
    for j in range(12):
        bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=5 if j < 5 else 3)
        block = bpy.context.object
        stone = block.data
        planes = [Vector((math.cos(a), math.sin(a), rng.uniform(-.42, .42))) *
                  rng.uniform(.86, 1.24) for a in (k * .785 + rng.random() * .46 for k in range(8))]
        planes += [Vector((.21, -.09, 1.4)), Vector((-.15, -.17, -1.61))]
        for v in stone.vertices:
            p = v.co.copy()
            p /= max(p.dot(d) for d in planes)
            warp = noise.noise(p * 2.8 + Vector((j, 0, 0)))
            seam = abs((p.z * 2.65 + p.x * .38 - p.y * .1 + .21 * warp + j * .47) % 1 - .5)
            split = abs(p.x + .21 * p.y - .15 * p.z + .16 * warp - .17)
            bite = .075 * math.exp(-17 * seam) + .14 * math.exp(-13 * split)
            p *= 1 + .115 * warp + .039 * noise.noise(p * 9.5) - bite
            v.co = p
        # Round the exposed lips of the fractures without closing the gullies.
        bm = bmesh.new()
        bm.from_mesh(stone)
        for _ in range(2 if j < 5 else 1):
            bmesh.ops.smooth_vert(bm, verts=bm.verts[:], factor=.4,
                                  use_axis_x=True, use_axis_y=True, use_axis_z=True)
        bm.to_mesh(stone)
        bm.free()
        for f in stone.polygons:
            f.use_smooth = True
        stone.update()
        for edge in stone.edges:
            edge.use_edge_sharp = False
        stone.materials.append(stone_mat)
        stones.append(stone)
        bpy.data.objects.remove(block, do_unlink=True)

    ground = BVHTree.FromPolygons([v.co for v in mesh.vertices], faces)

    def place(index, x, z, size, angle):
        rock = bpy.data.objects.new('Stratum', stones[index])
        collection.objects.link(rock)
        hit, normal, _, _ = ground.ray_cast(Vector((x, -z, 20)), Vector((0, 0, -1)))
        # Plant in the exported triangles. Sink ledges deeper on steep banks.
        rock.location = hit - normal * (size * (.19 + .38 * (1 - normal.z)))
        rock.scale = (size * rng.uniform(1, 1.6), size * rng.uniform(.56, 1), size * rng.uniform(.53, .92))
        rock.rotation_euler = (rng.uniform(-.21, .26), rng.uniform(-.36, .12), angle)

    # Offset shelves of rock with gullies and talus below. Leave the tower door clear.
    for j in range(54):
        a = rng.uniform(-2.26, 2.47)
        r = rng.uniform(8.7, 16.4)
        x, z = -25 - math.cos(a)*r, 3 + math.sin(a)*r
        if elevation(x, z) < -1.65 or (x > -21 and z < 1) or (x > -27 and z < -4):
            continue
        size = rng.uniform(1.47, 3.28)
        place(j % 5, x, z, size, .37 + rng.uniform(-.64, .35))
        for _ in range(rng.randrange(3, 10)):
            dx, dz = x + rng.uniform(-3, 3), z + rng.uniform(-3, 3)
            if math.hypot(dx+25, dz-3) > 5.8:
                place(rng.randrange(5, 12), dx, dz, rng.uniform(.18, .67)*size, rng.uniform(-.8, .83))
    for j in range(610):
        x, z = rng.uniform(-32, 46), rng.uniform(-20, 24)
        if -.82 < elevation(x, z) < 1.4 and noise.noise(Vector((x*.28, z*.28, 8))) > -.1:
            for _ in range(rng.randrange(2, 6)):
                place(rng.randrange(5, 12), x+rng.uniform(-.8, .8), z+rng.uniform(-.6, .6),
                      .06 + .48*rng.random()**3, rng.uniform(-3, 3))

    # Broken scree fans collect below steep crevices at the foot of the headland.
    for j in range(52):
        a = rng.uniform(-1.9, 1.65)
        for step in range(24):
            r = 11 + step * .33
            x, z = -25 - math.cos(a)*r, 3 + math.sin(a)*r
            if elevation(x, z) > rng.uniform(.0, .85):
                continue
            place(rng.randrange(5, 12), x, z, rng.uniform(.54, 1.38), rng.uniform(-.5, .5))
            for _ in range(rng.randrange(4, 12)):
                place(rng.randrange(5, 12), x+rng.uniform(-1, 1), z+rng.uniform(-1, 1),
                      rng.uniform(.09, .54), rng.uniform(-3, 3))
            break


def bake_contacts(ground, rocks):
    import random
    rng = random.Random(9581)
    # Only the export copies need unique colours. Leave linked stones in the .blend.
    bpy.context.view_layer.update()
    points = [v.co for v in ground.vertices]
    polygons = [f.vertices[:] for f in ground.polygons]
    for rock in rocks:
        start = len(points)
        points.extend(rock.matrix_world @ v.co for v in rock.data.vertices)
        polygons.extend(tuple(start + k for k in f.vertices) for f in rock.data.polygons)
    tree = BVHTree.FromPolygons(points, polygons)
    # A short cosine-weighted hemisphere, independent of sun direction.
    rays = []
    for k in range(16):
        r = math.sqrt((k + .5)/16)
        rays.append(Vector((r*math.cos(2.4*k), r*math.sin(2.4*k), math.sqrt(1-r*r))))
    for rock in rocks:
        if max(rock.scale) < .48:
            continue
        rock.data = rock.data.copy()
        data = rock.data
        colours = data.color_attributes.new(name='Exposure', type='BYTE_COLOR', domain='POINT')
        # Keep a stone's patch of the scan and its mineral tint constant across its faces.
        patch, tint = rng.random(), rng.random()
        normal_matrix = rock.matrix_world.to_3x3().inverted().transposed()
        for v in data.vertices:
            n = (normal_matrix @ v.normal).normalized()
            origin = rock.matrix_world @ v.co + .025*n
            frame = n.to_track_quat('Z', 'Y')
            occ = 0.0
            for d in rays:
                distance = tree.ray_cast(origin, frame @ d, 1.4)[3]
                if distance is not None:
                    occ += 1 - ramp(.08, 1.4, distance)
            light = 1 - occ / len(rays)
            colours.data[v.index].color = (light, patch, tint, 1)


if sys.argv[-1] != 'bake':
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = bpy.data.meshes.new('Shelf · 50 cm')
    coords = [point(i) for i in range(width * rows)]
    faces = [(i, i + width, i + width + 1, i + 1)
             for i in range((rows - 1) * width) if i % width != width - 1]
    mesh.from_pydata([(x, y, elevation(x, -y)) for x, y in coords], [], faces)
    obj = bpy.data.objects.new('Sand Cay', mesh)
    bpy.context.collection.objects.link(obj)
    for name, color in [('Reef', (.08, .39, .42)), ('Shell sand', (.88, .74, .49)),
                        ('Sea oats', (.20, .33, .08)), ('Limestone', (.38, .32, .25))]:
        mat = bpy.data.materials.new(name)
        mat.diffuse_color = (*color, 1)
        mesh.materials.append(mat)
    for f in mesh.polygons:
        f.use_smooth = True
        f.material_index = 0 if f.center.z < 0 else 1 if f.center.z < 1.4 else 3 if f.normal.z < .84 else 2
    sand_mat = scan_material('coast_sand_01', .28)
    stone_mat = scan_material('rock_face_03', .5)
    sand_mat.diffuse_color = (.88, .74, .49, 1)
    stone_mat.diffuse_color = (.38, .32, .25, 1)
    mesh.materials[1] = sand_mat
    mesh.materials[3] = stone_mat
    limestone()
    bpy.ops.object.empty_add(type='CIRCLE', location=(-25, -3, 6.35), radius=3.45)
    bpy.context.object.name = 'Lantern foundation'
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type == 'VIEW_3D':
                space = area.spaces.active
                space.shading.color_type = 'MATERIAL'
                space.region_3d.view_distance = 100
                space.clip_end = 1000
    (root / 'build').mkdir(exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=str(root / 'build/SandCay.blend'), compress=True)

grid = bpy.data.objects['Sand Cay'].data.vertices
if len(grid) != rows * width or any(math.dist(v.co.xy, point(v.index)) > .001 for v in grid):
    raise ValueError('Keep grid topology and X/Y positions fixed')
out = root / 'examples/demo/assets/sand-cay.r16'
out.write_bytes(b''.join(struct.pack('<H', round((v.co.z + 64) * 500)) for v in grid))

bpy.ops.object.select_all(action='DESELECT')
rocks = list(bpy.data.collections['Limestone'].objects)
bake_contacts(bpy.data.objects['Sand Cay'].data, rocks)
for rock in rocks:
    rock.select_set(True)
bpy.ops.export_scene.gltf(filepath=str(assets / 'outcrops.glb'), use_selection=True,
                          export_materials='NONE', export_vertex_color='ACTIVE',
                          export_format='GLB', export_yup=True)

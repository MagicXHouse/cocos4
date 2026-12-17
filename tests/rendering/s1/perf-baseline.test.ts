/**
 * S1-04 W-chain performance baseline harness (Jest + EmptyDevice + TS SceneCulling).
 *
 * Scope: CPU-side relative baseline for P01-P05 + a W-chain proxy for P07.
 * It is NOT a browser/device benchmark; it measures the TS culling pipeline
 * (update -> graph build -> SceneCulling.buildRenderQueues -> instancing upload).
 *
 * Run one scenario per process (memory isolation):
 *   S1_S04_SCENARIO=P01 S1_S04_OUT=<dir> node node_modules/jest/bin/jest.js --runInBand \
 *     --runTestsByPath tests/rendering/s1/perf-baseline.test.ts --silent \
 *     --modulePathIgnorePatterns "_repro|_s1build"
 * Without S1_S04_SCENARIO the suite is skipped, so normal `npm test` is unaffected.
 *
 * Env:
 *   S1_S04_OUT       output dir (frames.ndjson / p07.ndjson / names.json / sessions.ndjson)
 *   S1_S04_SCENARIO  P01 | P02 | P03-25 | P03-50 | P03-100 | P04-move0 | P04-move5 | P04-move100 |
 *                    P04-addremove | P05-2cam | P05-2cam+csm4 | P05-2cam+csm4+light | P07
 *   S1_S04_ROUNDS    default 5
 *   S1_S04_WARMUP    default 120 (per round, recorder off)
 *   S1_S04_FRAMES    default 600 (per round, recorder on; plus one off pass for diagnostic overhead)
 *   S1_S04_DIAG      "0" disables the off pass
 *   S1_LOGICAL_DIAG  "1" runs only the short P04-addremove membership checks
 *   S1_S04_P07_REPEATS default 3
 *
 * Scenes are all placed along -Z (object i at z=-i) with the camera at z=1000 looking -Z,
 * aspect 1, fov 12 degrees; object bounds are the capsule recipe (+-0.5 / +-1 / +-0.5).
 * Visibility is controlled by farClip (P03/P04) or by adding extra query specs (P05).
 */
import * as os from 'os';
import path from 'path';
import fs from 'fs-extra';
import { cclegacy, Vec3 } from '../../../cocos/core';
import { Node, Scene } from '../../../cocos/scene-graph';
import { Layers } from '../../../cocos/scene-graph/layers';
import { MeshRenderer } from '../../../cocos/3d/framework/mesh-renderer';
import { Camera, CameraProjection } from '../../../cocos/render-scene/scene/camera';
import { SphereLight } from '../../../cocos/render-scene/scene/sphere-light';
import { SceneCulling } from '../../../cocos/rendering/custom/scene-culling';
import {
    RenderGraph, RenderGraphValue, SceneData, RenderQueue, RenderData, CullingFlags,
} from '../../../cocos/rendering/custom/render-graph';
import { SceneFlags, LightInfo } from '../../../cocos/rendering/custom/types';
import { LayoutGraphData } from '../../../cocos/rendering/custom/layout-graph';
import { PipelineSceneData } from '../../../cocos/rendering/pipeline-scene-data';
import { Feature, Format } from '../../../cocos/gfx';
import {
    BASELINE_COUNTER_NAMES, BASELINE_TIMER_NAMES, BaselineCounter, BaselineMode,
    beginBaselineFrame, configureBaseline, endBaselineFrame, getBaselineFrames, getBaselineMode, resetBaseline,
} from '../../../cocos/render-baseline';
import type { RenderScene } from '../../../cocos/render-scene/core/render-scene';

const PHASE_ID = 0;
const CAMERA_Z = 1000;
const CAPSULE_MIN: [number, number, number] = [-0.5, -1, -0.5];
const CAPSULE_MAX: [number, number, number] = [0.5, 1, 0.5];

// same Mesh JSON recipe as tests/rendering/s1/fixture-abc.test.ts
const meshJson: any = [{
    '__type__': 'cc.Mesh',
    '_name': '',
    '_objFlags': 0,
    '_native': '.bin',
    '_struct': {
        'primitives': [{
            'primitiveMode': 7,
            'vertexBundelIndices': [0],
            'indexView': { 'offset': 73976, 'length': 24576, 'count': 6144, 'stride': 4 },
        }],
        'vertexBundles': [{
            'view': { 'offset': 0, 'length': 73976, 'count': 1321, 'stride': 56 },
            'attributes': [
                { 'name': 'a_position', 'format': 32, 'isNormalized': false },
                { 'name': 'a_normal', 'format': 32, 'isNormalized': false },
                { 'name': 'a_texCoord', 'format': 21, 'isNormalized': false },
                { 'name': 'a_tangent', 'format': 44, 'isNormalized': false },
                { 'name': 'a_texCoord1', 'format': 21, 'isNormalized': false },
            ],
        }],
        'minPosition': { '__type__': 'cc.Vec3', 'x': -0.5, 'y': -1, 'z': -0.5 },
        'maxPosition': { '__type__': 'cc.Vec3', 'x': 0.5, 'y': 1, 'z': 0.5 },
    },
    '_hash': 2864929873,
    '_allowDataAccess': true,
}];
const meshTemplate = JSON.stringify(meshJson);

function makeMesh (min: [number, number, number], max: [number, number, number]): any {
    const json = JSON.parse(meshTemplate);
    json[0]._struct.minPosition = { __type__: 'cc.Vec3', x: min[0], y: min[1], z: min[2] };
    json[0]._struct.maxPosition = { __type__: 'cc.Vec3', x: max[0], y: max[1], z: max[2] };
    const mesh = cclegacy.deserialize(json);
    mesh.reset({ data: new ArrayBuffer(20000), struct: mesh.struct });
    return mesh;
}

const now = (): number => (typeof performance !== 'undefined' ? performance.now() : Date.now());

function envInt (name: string, def: number): number {
    const raw = process.env[name];
    const v = raw ? parseInt(raw, 10) : def;
    return Number.isFinite(v) && v > 0 ? v : def;
}

function envIntAllowZero (name: string, def: number): number {
    const raw = process.env[name];
    if (raw === undefined || raw === '') { return def; }
    const v = parseInt(raw, 10);
    return Number.isFinite(v) && v >= 0 ? v : def;
}

function outDirOrThrow (): string {
    const dir = process.env.S1_S04_OUT;
    if (!dir) { throw new Error('S1_S04_OUT is required'); }
    fs.ensureDirSync(dir);
    return dir;
}

interface Obj { node: Node; mr: MeshRenderer; z: number; }

function makeCamera (device: any, scene: Scene, name: string, opts: { x?: number; z?: number; fovDeg: number; near?: number; far: number }): Camera {
    const camNode = new Node(name);
    camNode.layer = Layers.Enum.DEFAULT;
    scene.addChild(camNode);
    camNode.setPosition(new Vec3(opts.x ?? 0, 0, opts.z ?? CAMERA_Z));
    const cam = new Camera(device);
    cam.initialize({ name, node: camNode, projection: CameraProjection.PERSPECTIVE });
    cam.resize(1, 1);
    cam.fov = (opts.fovDeg * Math.PI) / 180;
    cam.nearClip = opts.near ?? 1;
    cam.farClip = opts.far;
    cam.visibility = Layers.Enum.DEFAULT;
    cam.node = camNode;
    camNode.updateWorldTransform();
    cam.update(true);
    return cam;
}

function addObject (scene: Scene, name: string, mesh: any, z: number): Obj {
    const node = new Node(name);
    node.layer = Layers.Enum.DEFAULT;
    scene.addChild(node);
    node.setPosition(new Vec3(0, 0, z));
    const mr = node.addComponent(MeshRenderer) as MeshRenderer;
    mr.mesh = mesh;
    mr.shadowCastingMode = MeshRenderer.ShadowCastingMode.ON;
    return { node, mr, z };
}

function setupInstancedModel (mr: MeshRenderer): void {
    const model: any = mr.model!;
    const subModel: any = model.subModels[0];
    const pass: any = subModel.passes[0];
    pass._phaseID = PHASE_ID;
    pass._batchingScheme = 1; // BatchingSchemes.INSTANCING
    const attrs = ['a_matWorld0', 'a_matWorld1', 'a_matWorld2'].map((name) => ({
        name, format: Format.RGBA32F, isNormalized: false, isInstanced: true, location: 0,
    }));
    subModel.UpdateInstancedAttributes(attrs as any);
    (subModel.descriptorSet as any).getTexture = (): any => ({ objectID: 0 });
    model.invalidateLocalData();
}

interface QuerySpec {
    name: string;
    camera: Camera;
    flags: SceneFlags;
    level?: number;
    shadingLight?: any;
    lightBounds?: boolean;
}

interface BuiltScenario {
    scene: Scene;
    renderScene: RenderScene;
    device: any;
    querySpecs: QuerySpec[];
    specsCount: number;
    objects: Obj[];
    beforeFrame?: (i: number) => void;
    resetRound?: () => void;
    restore?: () => void;
    info: Record<string, unknown>;
}

function buildSteadyScenario (id: string): BuiltScenario {
    const root = cclegacy.director.root as any;
    const device = root.device;

    const noQuery = id.endsWith('-noquery');
    const baseId = noQuery ? id.slice(0, -'-noquery'.length) : id;
    let objects = 100;
    let uniqueMeshes = false;
    let instanced = false;
    let far = 1105;
    let moveFraction = 0;
    let addRemove = false;
    let p05 = '';
    if (baseId === 'P01') {
        objects = 100; far = CAMERA_Z + 100 + 5;
    } else if (baseId === 'P02') {
        objects = 5000; uniqueMeshes = true; far = CAMERA_Z + 5000 + 5;
    } else if (baseId.startsWith('P03-')) {
        objects = 5000; instanced = true;
        const f = parseFloat(baseId.slice(4)) / 100;
        far = CAMERA_Z + Math.floor(5000 * f) + 2;
    } else if (baseId.startsWith('P04-move')) {
        objects = 5000; instanced = true; far = CAMERA_Z + 5000 + 5;
        moveFraction = parseFloat(baseId.slice('P04-move'.length)) / 100;
    } else if (baseId === 'P04-addremove') {
        objects = 5000; instanced = true; far = CAMERA_Z + 5000 + 5; addRemove = true;
    } else if (baseId.startsWith('P05-')) {
        objects = 5000; instanced = true; far = CAMERA_Z + 5000 + 5;
        p05 = baseId.slice('P05-'.length);
    } else {
        throw new Error(`unknown steady scenario: ${id}`);
    }

    const scene = new Scene(`s1-04-${id}`);
    cclegacy.director.runSceneImmediate(scene);
    const renderScene: RenderScene = scene.renderScene!;

    const sharedMesh = uniqueMeshes ? null : makeMesh(CAPSULE_MIN, CAPSULE_MAX);
    const objs: Obj[] = [];
    for (let i = 0; i < objects; i++) {
        const mesh = uniqueMeshes ? makeMesh(CAPSULE_MIN, CAPSULE_MAX) : sharedMesh;
        objs.push(addObject(scene, `o${i}`, mesh, -i));
    }

    const camWide = makeCamera(device, scene, 'cam-wide', { fovDeg: 12, far });
    let camNarrow: Camera | null = null;
    if (p05) { camNarrow = makeCamera(device, scene, 'cam-narrow', { fovDeg: 6, far: CAMERA_Z + 5000 + 5 }); }

    let restore: (() => void) | undefined;
    if (instanced) {
        const firstSubModel: any = (objs[0].mr.model as any).subModels[0];
        const sharedPass: any = firstSubModel.passes[0];
        const saved = { phaseID: sharedPass._phaseID, batchingScheme: sharedPass._batchingScheme };
        const savedFeature = device._features[Feature.INSTANCED_ARRAYS];
        device._features[Feature.INSTANCED_ARRAYS] = true;
        for (const o of objs) { setupInstancedModel(o.mr); }
        restore = (): void => {
            sharedPass._phaseID = saved.phaseID;
            sharedPass._batchingScheme = saved.batchingScheme;
            device._features[Feature.INSTANCED_ARRAYS] = savedFeature;
        };
    } else {
        // The builtin fallback pass of EmptyDevice does not carry a valid phaseID; give it the
        // harness phase so fillRenderQueues actually produces draw items (same trick as fixture C02).
        const savedPasses: Array<{ pass: any; phaseID: any }> = [];
        const seen = new Set<any>();
        for (const o of objs) {
            const model: any = o.mr.model;
            for (const sm of model.subModels as any[]) {
                for (const pass of sm.passes as any[]) {
                    if (seen.has(pass)) { continue; }
                    seen.add(pass);
                    savedPasses.push({ pass, phaseID: pass._phaseID });
                    pass._phaseID = PHASE_ID;
                }
            }
        }
        restore = (): void => {
            for (const s of savedPasses) { s.pass._phaseID = s.phaseID; }
        };
    }

    const querySpecs: QuerySpec[] = [];
    let sphereLight: any = null;
    if (!p05) {
        querySpecs.push({ name: 'Wide', camera: camWide, flags: SceneFlags.OPAQUE });
    } else {
        // two cameras, each with a duplicate Scene vertex (same query key) to model request reuse
        for (const [n, c] of [['Wide', camWide], ['Narrow', camNarrow!]] as Array<[string, Camera]>) {
            querySpecs.push({ name: n, camera: c, flags: SceneFlags.OPAQUE });
            querySpecs.push({ name: `${n}#dup`, camera: c, flags: SceneFlags.OPAQUE });
        }
        if (p05.includes('csm4')) {
            for (let level = 0; level < 4; level++) {
                for (const suffix of ['', '#dup']) {
                    querySpecs.push({ name: `CSM-L${level}${suffix}`, camera: camWide, flags: SceneFlags.SHADOW_CASTER, level });
                }
            }
        }
        if (p05.includes('+light')) {
            const lightNode = new Node('light-a');
            lightNode.layer = Layers.Enum.DEFAULT;
            scene.addChild(lightNode);
            lightNode.setPosition(new Vec3(0, 0, -1500));
            lightNode.updateWorldTransform();
            sphereLight = new SphereLight();
            sphereLight.node = lightNode;
            sphereLight.range = 800;
            sphereLight.visibility = Layers.Enum.DEFAULT;
            sphereLight.update();
            for (const [n, c] of [['Wide', camWide], ['Narrow', camNarrow!]] as Array<[string, Camera]>) {
                for (const suffix of ['', '#dup']) {
                    querySpecs.push({
                        name: `Light-${n}${suffix}`, camera: c, flags: SceneFlags.OPAQUE,
                        shadingLight: sphereLight, lightBounds: true,
                    });
                }
            }
        }
    }

    if (noQuery) { querySpecs.length = 0; }

    let beforeFrame: ((i: number) => void) | undefined;
    let resetRound: (() => void) | undefined;
    if (moveFraction > 0) {
        const moved = moveFraction >= 1
            ? objs
            : objs.filter((_, idx) => (Math.round(moveFraction * 100) === 5 ? idx % 20 === 0 : false));
        beforeFrame = (i: number): void => {
            const y = (i % 2 === 0) ? 0.5 : -0.5;
            for (const o of moved) { o.node.setPosition(0, y, o.z); }
        };
        resetRound = (): void => {
            for (const o of moved) { o.node.setPosition(0, 0, o.z); }
        };
    }
    if (addRemove) {
        const churn = 100;
        let nextId = objects;
        beforeFrame = (): void => {
            for (let k = 0; k < churn && objs.length > 0; k++) {
                const o = objs.shift()!;
                o.node.parent = null;
                o.node.destroy();
            }
            for (let k = 0; k < churn; k++) {
                const id = nextId++;
                const o = addObject(scene, `n${id}`, sharedMesh, -(id % objects));
                if (instanced) { setupInstancedModel(o.mr); }
                objs.push(o);
            }
        };
    }

    return {
        scene, renderScene, device, querySpecs, specsCount: querySpecs.length, objects: objs,
        beforeFrame, resetRound, restore,
        info: {
            objects: objs.length, uniqueMeshes, instanced, far, moveFraction, addRemove: addRemove ? 100 : 0,
            cameras: p05 ? 2 : 1, p05: p05 || 'single-camera', noQuery,
        },
    };
}

function makeCapture (built: BuiltScenario): () => void {
    const culling = new SceneCulling();
    const pplSceneData = new PipelineSceneData();
    const lg = new LayoutGraphData();
    const cmdBuffer: any = { updateBuffer: (): void => {} };
    let frameNo = 0;
    return (): void => {
        frameNo += 1;
        const { renderScene, querySpecs } = built;
        renderScene.update(frameNo);
        const rg = new RenderGraph();
        for (const s of querySpecs) {
            const queue = new RenderQueue(0, PHASE_ID);
            const queueV = rg.addVertex<any>(
                RenderGraphValue.Queue as any, queue, `queue-${s.name}`, '', new RenderData(), true, rg.N,
            );
            const lightInfo = s.level !== undefined ? new LightInfo(null, s.level, false, null) : new LightInfo();
            const cullingFlags = s.lightBounds
                ? (CullingFlags.CAMERA_FRUSTUM | CullingFlags.LIGHT_BOUNDS)
                : CullingFlags.CAMERA_FRUSTUM;
            const sd = new SceneData(renderScene, s.camera, s.flags, lightInfo, cullingFlags, s.shadingLight ?? null);
            rg.addVertex<any>(RenderGraphValue.Scene as any, sd, `scene-${s.name}`, '', new RenderData(), true, queueV);
        }
        culling.clear();
        culling.buildRenderQueues(rg, lg, pplSceneData);
        culling.uploadInstancing(cmdBuffer);
    };
}

function recordSession (outDir: string, row: Record<string, unknown>): void {
    fs.appendFileSync(path.join(outDir, 'sessions.ndjson'), `${JSON.stringify(row)}\n`, 'utf8');
}

function writeNames (outDir: string): void {
    fs.writeFileSync(path.join(outDir, 'names.json'), `${JSON.stringify({
        timers: BASELINE_TIMER_NAMES, counters: BASELINE_COUNTER_NAMES,
    }, undefined, 2)}\n`, 'utf8');
}

function runMembershipDiagnostic (): void {
    const dir = outDirOrThrow();
    writeNames(dir);
    expect(getBaselineMode()).toBe(BaselineMode.OFF);
    configureBaseline();
    const built = buildSteadyScenario('P04-addremove');
    const { renderScene, objects } = built;
    const capture = makeCapture(built);
    // P04 assigns unique immutable names at creation. A pooled Model or a queue index is not an ID.
    const subIds = new WeakMap<object, string>();
    const idOf = (entity: unknown): string => {
        const id = (entity as { node?: Node }).node?.name ?? subIds.get(entity as object);
        if (!id) { throw new Error('Unidentified P04 entity'); }
        return id;
    };
    const checkScene = (): void => {
        const models = renderScene.models;
        expect(models.length).toBe(5000);
        expect(models.every((m) => m.scene === renderScene)).toBe(true);
        const ids = models.map(idOf);
        expect(new Set(ids).size).toBe(models.length);
        expect(ids.sort()).toEqual(objects.map((o) => o.node.name).sort());
        for (const model of models) {
            for (const sub of model.subModels) { subIds.set(sub, model.node.name); }
        }
    };
    const finish = (kind: string, added: string[], removed: string[], refreshed: string[]): void => {
        checkScene();
        capture();
        endBaselineFrame();
        const sample = getBaselineFrames().slice(-1)[0];
        const { frame, counters, membership } = sample;
        const events = membership!.events!;
        const actualAdded = events.filter((e) => e.logical && e.added).map((e) => e.id);
        const actualRemoved = events.filter((e) => e.logical && !e.added).map((e) => e.id);
        const net = membership!.additions - membership!.removals;
        const row = { kind, frame, counters, membership, net, total: renderScene.models.length };
        fs.appendFileSync(path.join(dir, 'diagnostic.ndjson'), JSON.stringify(row) + '\n');
        const groups = { kind, frame, added, actualAdded, removed, actualRemoved, refreshed };
        fs.appendFileSync(path.join(dir, 'ids.ndjson'), JSON.stringify(groups) + '\n');
        expect(actualAdded).toEqual(added);
        expect(actualRemoved).toEqual(removed);
        expect(events.filter((e) => !e.logical && e.added).map((e) => e.id)).toEqual(refreshed);
        expect(events.filter((e) => !e.logical && !e.added).map((e) => e.id)).toEqual(refreshed);
        expect(counters[BaselineCounter.Registrations]).toBe(added.length + refreshed.length);
        expect(counters[BaselineCounter.Removals]).toBe(removed.length + refreshed.length);
        expect(counters[BaselineCounter.Models]).toBe(5000);
        expect(membership!.additions).toBe(added.length);
        expect(membership!.removals).toBe(removed.length);
        expect(net).toBe(0);
    };
    try {
        beginBaselineFrame(-1);
        built.beforeFrame!(-1);
        capture();
        endBaselineFrame();
        expect(getBaselineFrames()).toEqual([]);
        checkScene();
        configureBaseline({ mode: BaselineMode.PERFORMANCE | BaselineMode.CORRECTNESS, idOf });
        for (let frame = 0; frame < 2; ++frame) {
            // Independent oracle: compare actual workload nodes, then verify all live render models.
            const before = new Map(objects.map((o) => [o.node, o.node.name] as const));
            beginBaselineFrame(frame);
            built.beforeFrame!(frame);
            const added: string[] = [];
            for (const { node } of objects) {
                if (!before.delete(node)) { added.push(node.name); }
            }
            const removed = Array.from(before.values());
            expect(added.length).toBe(100);
            expect(removed.length).toBe(100);
            finish('P04-addremove', added, removed, added);
        }
        beginBaselineFrame(2);
        finish('idle', [], [], []);

        const { mr, node } = objects[0];
        const model = mr.model!;
        beginBaselineFrame(3);
        // Two redundant bindings, followed by two real exits and entries of the same ID.
        for (let i = 0; i < 2; ++i) { mr.mesh = mr.mesh; }
        setupInstancedModel(mr);
        for (let i = 0; i < 2; ++i) {
            mr.enabled = false;
            expect(model.scene).toBeNull();
            expect(renderScene.models.includes(model)).toBe(false);
            mr.enabled = true;
            expect(mr.model).toBe(model);
            expect(model.scene).toBe(renderScene);
        }
        const twice = [node.name, node.name];
        finish('refresh-and-reenable', twice, twice, twice);
        expect(getBaselineFrames()[3].membership!.events!.map((e) => [e.added, e.logical])).toEqual([
            [false, false], [true, false], [false, false], [true, false],
            [false, true], [true, true], [false, true], [true, true],
        ]);

        configureBaseline({ mode: BaselineMode.PERFORMANCE, idOf: () => { throw new Error('Unexpected ID lookup'); } });
        beginBaselineFrame(4);
        built.beforeFrame!(4);
        capture();
        endBaselineFrame();
        const perf = getBaselineFrames()[0];
        fs.writeFileSync(path.join(dir, 'performance.json'), JSON.stringify(perf));
        expect(perf.membership).toEqual({ additions: 100, removals: 100 });
        expect(perf.membership!.events).toBeUndefined();
        expect(perf.counters.slice(0, 3)).toEqual([200, 200, 5000]);
    } finally {
        resetBaseline();
        built.restore?.();
    }
    expect(getBaselineMode()).toBe(BaselineMode.OFF);
}

function runSteady (id: string): void {
    const outDir = outDirOrThrow();
    const rounds = envIntAllowZero('S1_S04_ROUNDS', 5);
    const offRounds = envIntAllowZero('S1_S04_OFF_ROUNDS', 1);
    const warmup = envInt('S1_S04_WARMUP', 120);
    const record = envInt('S1_S04_FRAMES', 600);
    const diag = offRounds > 0 && process.env.S1_S04_DIAG !== '0';

    const built = buildSteadyScenario(id);
    const capture = makeCapture(built);
    const rows: any[] = [];
    try {
        for (let round = 1; round <= rounds; round++) {
            resetBaseline();
            built.resetRound?.();
            for (let i = 0; i < warmup; i++) {
                built.beforeFrame?.(i);
                capture();
            }
            configureBaseline({ mode: BaselineMode.PERFORMANCE, maxFrames: record + 8 });
            const frameMs: number[] = [];
            for (let i = 0; i < record; i++) {
                beginBaselineFrame(i);
                const t0 = now();
                built.beforeFrame?.(i);
                capture();
                frameMs.push(now() - t0);
                endBaselineFrame();
            }
            const frames = getBaselineFrames();
            for (let i = 0; i < frames.length; i++) {
                rows.push({
                    scenario: id, kind: 'record-on', round, frame: i, frame_ms: frameMs[i],
                    timers: frames[i].timers, counters: frames[i].counters, membership: frames[i].membership,
                });
            }
            resetBaseline();
        }
        if (diag) {
            for (let round = 1; round <= offRounds; round++) {
                resetBaseline();
                built.resetRound?.();
                for (let i = 0; i < warmup; i++) {
                    built.beforeFrame?.(i);
                    capture();
                }
                const ms: number[] = [];
                for (let i = 0; i < record; i++) {
                    const t0 = now();
                    built.beforeFrame?.(i);
                    capture();
                    ms.push(now() - t0);
                }
                for (let i = 0; i < record; i++) {
                    rows.push({ scenario: id, kind: 'record-off', round, frame: i, frame_ms: ms[i] });
                }
            }
        }
        fs.appendFileSync(path.join(outDir, 'frames.ndjson'), `${rows.map((r) => JSON.stringify(r)).join('\n')}\n`, 'utf8');
        writeNames(outDir);
        recordSession(outDir, {
            scenario: id, kind: 'steady', rounds, offRounds, warmup, record, diag,
            ...built.info, node: process.version, platform: process.platform, arch: process.arch,
            cpu: (os.cpus()[0] || {}).model, totalMemMb: Math.round(os.totalmem() / 1048576),
            at: new Date().toISOString(),
        });
    } finally {
        built.restore?.();
    }
}

// ---------------------------------------------------------------------------
// P07 W-chain proxy: cold object creation (unique meshes), cached batch instantiation, destroy
// ---------------------------------------------------------------------------

function makeP07Capture (scene: Scene, renderScene: RenderScene, device: any, far: number): { capture: () => void; dispose: () => void } {
    const cam = makeCamera(device, scene, 'cam-wide', { fovDeg: 12, far });
    const culling = new SceneCulling();
    const pplSceneData = new PipelineSceneData();
    const lg = new LayoutGraphData();
    const cmdBuffer: any = { updateBuffer: (): void => {} };
    const spec: QuerySpec = { name: 'Wide', camera: cam, flags: SceneFlags.OPAQUE };
    let frameNo = 0;
    return {
        capture: (): void => {
            frameNo += 1;
            renderScene.update(frameNo);
            const rg = new RenderGraph();
            const queue = new RenderQueue(0, PHASE_ID);
            const qv = rg.addVertex<any>(RenderGraphValue.Queue as any, queue, 'queue-wide', '', new RenderData(), true, rg.N);
            const sd = new SceneData(renderScene, spec.camera, spec.flags, new LightInfo(), CullingFlags.CAMERA_FRUSTUM, null);
            rg.addVertex<any>(RenderGraphValue.Scene as any, sd, 'scene-wide', '', new RenderData(), true, qv);
            culling.clear();
            culling.buildRenderQueues(rg, lg, pplSceneData);
            culling.uploadInstancing(cmdBuffer);
        },
        dispose: (): void => {
            culling.clear();
        },
    };
}

function runP07 (): void {
    const outDir = outDirOrThrow();
    const repeats = envInt('S1_S04_P07_REPEATS', 3);
    const rows: any[] = [];
    const root = cclegacy.director.root as any;
    const device = root.device;

    for (let rep = 1; rep <= repeats; rep++) {
        // cold: 500 objects, each with a unique Mesh deserialized from the Mesh JSON
        {
            const scene = new Scene(`s1-04-p07-cold-${rep}`);
            cclegacy.director.runSceneImmediate(scene);
            const renderScene: RenderScene = scene.renderScene!;
            const heapBefore = process.memoryUsage().heapUsed;
            let t = now();
            const meshes: any[] = [];
            for (let i = 0; i < 500; i++) { meshes.push(makeMesh(CAPSULE_MIN, CAPSULE_MAX)); }
            const meshMs = now() - t;
            t = now();
            const objs: Obj[] = [];
            for (let i = 0; i < 500; i++) { objs.push(addObject(scene, `u${i}`, meshes[i], -i)); }
            const registerMs = now() - t;
            const heapLoaded = process.memoryUsage().heapUsed;
            const cap = makeP07Capture(scene, renderScene, device, CAMERA_Z + 500 + 5);
            t = now();
            cap.capture();
            const firstFrameMs = now() - t;
            const heapFirst = process.memoryUsage().heapUsed;
            t = now();
            for (const o of objs) { o.node.parent = null; o.node.destroy(); }
            const destroyMs = now() - t;
            const heapDestroy = process.memoryUsage().heapUsed;
            cap.dispose();
            rows.push({
                scenario: 'P07', phase: 'cold-unique-mesh', repeat: rep, count: 500,
                mesh_ms: meshMs, register_ms: registerMs, first_frame_ms: firstFrameMs, destroy_ms: destroyMs,
                heap_before: heapBefore, heap_after_load: heapLoaded, heap_after_first_frame: heapFirst, heap_after_destroy: heapDestroy,
            });
        }
        // cached: 5000 objects, one shared Mesh; only node/component creation is measured
        {
            const scene = new Scene(`s1-04-p07-cached-${rep}`);
            cclegacy.director.runSceneImmediate(scene);
            const renderScene: RenderScene = scene.renderScene!;
            const mesh = makeMesh(CAPSULE_MIN, CAPSULE_MAX);
            const heapBefore = process.memoryUsage().heapUsed;
            let t = now();
            const objs: Obj[] = [];
            for (let i = 0; i < 5000; i++) { objs.push(addObject(scene, `c${i}`, mesh, -i)); }
            const registerMs = now() - t;
            const heapLoaded = process.memoryUsage().heapUsed;
            const cap = makeP07Capture(scene, renderScene, device, CAMERA_Z + 5000 + 5);
            t = now();
            cap.capture();
            const firstFrameMs = now() - t;
            const heapFirst = process.memoryUsage().heapUsed;
            t = now();
            for (const o of objs) { o.node.parent = null; o.node.destroy(); }
            const destroyMs = now() - t;
            const heapDestroy = process.memoryUsage().heapUsed;
            cap.dispose();
            rows.push({
                scenario: 'P07', phase: 'cached-shared-mesh', repeat: rep, count: 5000,
                mesh_ms: 0, register_ms: registerMs, first_frame_ms: firstFrameMs, destroy_ms: destroyMs,
                heap_before: heapBefore, heap_after_load: heapLoaded, heap_after_first_frame: heapFirst, heap_after_destroy: heapDestroy,
            });
        }
    }
    fs.writeFileSync(path.join(outDir, 'p07.ndjson'), `${rows.map((r) => JSON.stringify(r)).join('\n')}\n`, 'utf8');
    recordSession(outDir, {
        scenario: 'P07', kind: 'p07', repeats,
        note: 'W-chain proxy: Mesh JSON deserialize + node/component creation + first capture + destroy calls; no Prefab/JSB decode',
        node: process.version, platform: process.platform, arch: process.arch,
        cpu: (os.cpus()[0] || {}).model, totalMemMb: Math.round(os.totalmem() / 1048576),
        at: new Date().toISOString(),
    });
}

const SCENARIO = process.env.S1_S04_SCENARIO || '';

if (!SCENARIO) {
    test.skip('S1-04 W-chain baseline (set S1_S04_SCENARIO to run)', () => { /* skipped */ });
} else {
    describe(`S1-04 W-chain baseline [${SCENARIO}]`, () => {
        let savedRendering: unknown;
        beforeAll(() => {
            savedRendering = cclegacy.rendering;
            cclegacy.rendering = {
                getPassID: (): number => 0,
                getPhaseID: (): number => 0,
                INVALID_ID: 0xFFFFFFFF,
                enableEffectImport: false,
            } as any;
        });
        afterAll(() => {
            cclegacy.rendering = savedRendering;
            resetBaseline();
        });
        test('run scenario', () => {
            if (SCENARIO === 'P04-addremove' && process.env.S1_LOGICAL_DIAG === '1') {
                runMembershipDiagnostic();
                return;
            }
            if (SCENARIO === 'P07') { runP07(); } else { runSteady(SCENARIO); }
        }, 60 * 60 * 1000);
    });
}

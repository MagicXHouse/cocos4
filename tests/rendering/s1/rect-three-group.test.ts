/**
 * S1 rectification W-chain three-group external harness (A0/A1/A2).
 *
 * One scenario per process, one group per process:
 *   S1_RECT_GROUP=A0|A1|A2 S1_RECT_SCENARIO=P01|P03-100 S1_RECT_OUT=<dir>
 *   node node_modules/jest/bin/jest.js tests/rendering/s1/rect-three-group.test.ts --runInBand
 *
 * A0: engine 7ee8b56301 (no render-baseline hooks/module), this exact payload.
 * A1: rectified engine, render-baseline hooks compiled but OFF (no collector calls).
 * A2: rectified engine, render-baseline PERFORMANCE mode active around each record frame.
 *
 * The engine is selected by the checkout the test file runs in. The A2 collector is loaded lazily
 * with a dynamic require only for group A2, so this same source can run unchanged on the A0
 * baseline checkout (which has no render-baseline module).
 *
 * External timers:
 *   frame_ms  = payload only (beforeFrame + update + graph + cull + upload)
 *   total_ms  = whole record step, including A2 begin/endBaselineFrame
 *   cpu_ms    = process.cpuUsage() delta over the record loop (per record frame)
 * Direct observations (visible list hash/count, draws, batches, uploaded bytes, world-X summary)
 * are read from engine outputs independently of the recorder.
 */
import path from 'path';
import fs from 'fs-extra';
import { cclegacy, Vec3 } from '../../../cocos/core';
import { Node, Scene } from '../../../cocos/scene-graph';
import { Layers } from '../../../cocos/scene-graph/layers';
import { MeshRenderer } from '../../../cocos/3d/framework/mesh-renderer';
import { Camera, CameraProjection } from '../../../cocos/render-scene/scene/camera';
import { SceneCulling } from '../../../cocos/rendering/custom/scene-culling';
import {
    RenderGraph, RenderGraphValue, SceneData, RenderQueue, RenderData, CullingFlags,
} from '../../../cocos/rendering/custom/render-graph';
import { SceneFlags, LightInfo } from '../../../cocos/rendering/custom/types';
import { LayoutGraphData } from '../../../cocos/rendering/custom/layout-graph';
import { PipelineSceneData } from '../../../cocos/rendering/pipeline-scene-data';
import { Feature, Format } from '../../../cocos/gfx';
import type { RenderScene } from '../../../cocos/render-scene/core/render-scene';

const PHASE_ID = 0;
const CAMERA_Z = 1000;
const CAPSULE_MIN: [number, number, number] = [-0.5, -1, -0.5];
const CAPSULE_MAX: [number, number, number] = [0.5, 1, 0.5];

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

interface Built {
    scene: Scene;
    renderScene: RenderScene;
    camera: Camera;
    objects: Array<{ node: Node; mr: MeshRenderer; z: number }>;
    restore: () => void;
    info: Record<string, unknown>;
}

function buildScenario (id: string): Built {
    const root = cclegacy.director.root as any;
    const device = root.device;
    let objects = 100;
    let far = CAMERA_Z + 100 + 5;
    let instanced = false;
    if (id === 'P01') {
        objects = 100;
    } else if (id === 'P03-100') {
        objects = 5000;
        instanced = true;
        far = CAMERA_Z + 5000 + 5;
    } else {
        throw new Error(`unknown rectification scenario: ${id}`);
    }

    const scene = new Scene(`s1-rect-${id}`);
    cclegacy.director.runSceneImmediate(scene);
    const renderScene: RenderScene = scene.renderScene!;
    const sharedMesh = makeMesh(CAPSULE_MIN, CAPSULE_MAX);
    const objs: Array<{ node: Node; mr: MeshRenderer; z: number }> = [];
    for (let i = 0; i < objects; i++) {
        const node = new Node(`o${i}`);
        node.layer = Layers.Enum.DEFAULT;
        scene.addChild(node);
        node.setPosition(new Vec3(0, 0, -i));
        const mr = node.addComponent(MeshRenderer) as MeshRenderer;
        mr.mesh = sharedMesh;
        mr.shadowCastingMode = MeshRenderer.ShadowCastingMode.ON;
        objs.push({ node, mr, z: -i });
    }
    const camNode = new Node('cam-wide');
    camNode.layer = Layers.Enum.DEFAULT;
    scene.addChild(camNode);
    camNode.setPosition(new Vec3(0, 0, CAMERA_Z));
    const camera = new Camera(device);
    camera.initialize({ name: 'Wide', node: camNode, projection: CameraProjection.PERSPECTIVE });
    camera.resize(1, 1);
    camera.fov = (12 * Math.PI) / 180;
    camera.nearClip = 1;
    camera.farClip = far;
    camera.visibility = Layers.Enum.DEFAULT;
    camera.node = camNode;
    camNode.updateWorldTransform();
    camera.update(true);

    let restore: () => void;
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

    return {
        scene, renderScene, camera, objects: objs, restore,
        info: { objects, instanced, far },
    };
}

function fnv1a (text: string): number {
    let h = 0x811c9dc5;
    for (let i = 0; i < text.length; i++) {
        h ^= text.charCodeAt(i);
        h = Math.imul(h, 0x01000193) >>> 0;
    }
    return h >>> 0;
}

function runScenario (): void {
    const group = process.env.S1_RECT_GROUP || '';
    const scenarioId = process.env.S1_RECT_SCENARIO || '';
    const outDir = process.env.S1_RECT_OUT || '';
    if (!group || !scenarioId || !outDir) {
        throw new Error('S1_RECT_GROUP, S1_RECT_SCENARIO and S1_RECT_OUT are required');
    }
    const rounds = envInt('S1_RECT_ROUNDS', 5);
    const warmup = envInt('S1_RECT_WARMUP', 120);
    const record = envInt('S1_RECT_FRAMES', 600);
    fs.ensureDirSync(outDir);

    // Loaded only for A2; A0 baseline checkouts have no render-baseline module.
    // eslint-disable-next-line @typescript-eslint/no-var-requires
    const collector: any = group === 'A2' ? require('../../../cocos/render-baseline') : null;

    const built = buildScenario(scenarioId);
    const culling = new SceneCulling();
    const pplSceneData = new PipelineSceneData();
    const lg = new LayoutGraphData();
    let frameNo = 0;
    let lastUploadBytes = 0;
    const cmdBuffer: any = {
        updateBuffer: (_vb: unknown, _data: unknown, size: number): void => { lastUploadBytes += size; },
    };
    const observe = (): Record<string, unknown> => {
        const visibleModels = culling.frustumCullingResults[0] ?? [];
        const ids = visibleModels.map((m: any) => m?.node?.name ?? '?');
        let draws = 0;
        let batches = 0;
        let instances = 0;
        let worldXSum = 0;
        let worldXHash = '0';
        const queues = culling.renderQueues.slice(0, culling.numRenderQueues);
        for (const q of queues) {
            draws += q.opaqueQueue.instances.length + q.transparentQueue.instances.length;
            for (const iq of [q.opaqueInstancingQueue, q.transparentInstancingQueue]) {
                for (const ib of iq.instanceBuffers) {
                    for (const inst of ib.instances) {
                        if (!inst.count) { continue; }
                        batches += 1;
                        instances += inst.count;
                        const strideF = inst.stride / 4;
                        const floats = new Float32Array(inst.data.buffer, inst.data.byteOffset, inst.count * strideF);
                        for (let i = 0; i < inst.count; i++) {
                            const x = floats[i * strideF + 3];
                            worldXSum += x;
                        }
                    }
                }
            }
        }
        worldXHash = String(fnv1a(String(worldXSum)));
        return {
            frame: frameNo,
            models: built.renderScene.models.length,
            visibleCount: ids.length,
            visibleHash: fnv1a(ids.join('|')),
            visibleHead: ids.slice(0, 4),
            visibleTail: ids.slice(-4),
            queues: culling.numRenderQueues,
            draws,
            batches,
            instances,
            uploadBytes: lastUploadBytes,
            worldXSum,
            worldXHash,
            cameraName: built.camera.name,
        };
    };

    const capture = (): void => {
        frameNo += 1;
        lastUploadBytes = 0;
        built.renderScene.update(frameNo);
        const rg = new RenderGraph();
        const queue = new RenderQueue(0, PHASE_ID);
        const queueV = rg.addVertex<any>(
            RenderGraphValue.Queue as any, queue, 'queue-wide', '', new RenderData(), true, rg.N,
        );
        rg.addVertex<any>(
            RenderGraphValue.Scene as any,
            new SceneData(built.renderScene, built.camera, SceneFlags.OPAQUE, new LightInfo(),
                CullingFlags.CAMERA_FRUSTUM, null),
            'scene-wide', '', new RenderData(), true, queueV,
        );
        culling.clear();
        culling.buildRenderQueues(rg, lg, pplSceneData);
        culling.uploadInstancing(cmdBuffer);
    };

    const rows: any[] = [];
    try {
        for (let round = 1; round <= rounds; round++) {
            if (collector) { collector.resetBaseline(); }
            for (let i = 0; i < warmup; i++) { capture(); }

            if (collector) {
                collector.configureBaseline({
                    mode: collector.BaselineMode.PERFORMANCE, maxFrames: record + 8, detail: false,
                });
            }
            const frameMs: number[] = [];
            const totalMs: number[] = [];
            const cpu0 = process.cpuUsage();
            for (let i = 0; i < record; i++) {
                const t0 = now();
                if (collector) { collector.beginBaselineFrame(i); }
                const t1 = now();
                capture();
                const t2 = now();
                if (collector) { collector.endBaselineFrame(); }
                const t3 = now();
                frameMs.push(t2 - t1);
                totalMs.push(t3 - t0);
            }
            const cpu1 = process.cpuUsage(cpu0);
            const cpuMs = (cpu1.user + cpu1.system) / 1000;

            let collectorInfo: Record<string, unknown> | null = null;
            if (collector) {
                const frames = collector.getBaselineFrames();
                // FrustumQueriesExecuted = 8 in BaselineCounter; timers[5] = CullTotal.
                const last = frames.length ? frames[frames.length - 1] : null;
                collectorInfo = {
                    mode: typeof collector.getBaselineMode === 'function' ? collector.getBaselineMode() : null,
                    correctnessEnabled: typeof collector.isBaselineCorrectnessEnabled === 'function'
                        ? collector.isBaselineCorrectnessEnabled() : null,
                    detailEnabled: typeof collector.isBaselinePerformanceDetailEnabled === 'function'
                        ? collector.isBaselinePerformanceDetailEnabled() : null,
                    frames: frames.length,
                    lastCounters: last ? last.counters : null,
                    lastTimers: last ? last.timers : null,
                    lastQueries: last ? (last.queries || []).length : null,
                    lastMerges: last ? (last.merges || []).length : null,
                    lastQueues: last ? (last.queues || []).length : null,
                    active: frames.length === record && !!last && last.counters[8] >= 1,
                };
                expect(frames.length).toBe(record);
                expect(last).not.toBeNull();
                expect(last.counters[8]).toBeGreaterThanOrEqual(1);
                expect(last.timers[5]).toBeGreaterThan(0);
                collector.resetBaseline();
            }
            const observation = observe();
            rows.push({
                group, scenario: scenarioId, round, warmup, record,
                frameMs, totalMs, cpuMsPerFrame: cpuMs / record,
                observation, collector: collectorInfo, info: built.info,
            });
        }
        fs.appendFileSync(path.join(outDir, 'sessions.ndjson'),
            rows.map((r) => JSON.stringify(r)).join('\n') + '\n', 'utf8');
    } finally {
        built.restore();
    }
}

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
});

const maybe = process.env.S1_RECT_GROUP && process.env.S1_RECT_SCENARIO && process.env.S1_RECT_OUT
    ? test : test.skip;
maybe('S1 rectification three-group external run', () => {
    runScenario();
}, 900000);

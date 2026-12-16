/**
 * S1-02 deterministic scene fixture (fixture-abc).
 *
 * Drives the real TS culling path (SceneCulling.buildRenderQueues) in Jest with EmptyDevice.
 * Objects: A (mesh M1), C (mesh M2, out of every frustum), B (mesh M1, shares the same Mesh object as A).
 * Views: Left / Right / Wide / Shadow (dedicated camera + castShadow query).
 * Steps 0..5 match D:\data\cocos重构\S1-基线\S1-02\expected.json (hand-written first).
 *
 * The fixture does not go through Executor/WebPipeline. It builds a minimal RenderGraph
 * (Queue -> Scene vertices) and reads SceneCulling results directly.
 *
 * Optional: set env S1_S02_OUT to a file path to dump one NDJSON line per step.
 */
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
import {
    BaselineCounter, BaselineMode, BaselineTimer,
    beginBaselineFrame, configureBaseline, endBaselineFrame, getBaselineFrames, resetBaseline,
} from '../../../cocos/render-baseline';
import type { Model } from '../../../cocos/render-scene/scene';
import type { RenderScene } from '../../../cocos/render-scene/core/render-scene';

const PHASE_ID = 0;

// Mesh JSON recipe from tests/core/components/lod-group.test.ts:107-183 (Capsule bounds ±0.5/±1/±0.5).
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

function makeMesh (min: [number, number, number], max: [number, number, number]): any {
    const json = JSON.parse(JSON.stringify(meshJson));
    json[0]._struct.minPosition = { __type__: 'cc.Vec3', x: min[0], y: min[1], z: min[2] };
    json[0]._struct.maxPosition = { __type__: 'cc.Vec3', x: max[0], y: max[1], z: max[2] };
    const mesh = cclegacy.deserialize(json);
    mesh.reset({ data: new ArrayBuffer(20000), struct: mesh.struct });
    return mesh;
}

interface ViewDef {
    name: string;
    camera: Camera;
    shadow: boolean;
}

interface StepObs {
    views: Record<string, { visible: string[]; requestedBy: number }>;
    viewOrder: string[];
    numFrustumCulling: number;
    numRenderQueues: number;
    models: number;
    instancing: Record<string, Array<{ count: number; worldX: number[] }>>;
}

function makeFixture () {
    const root = cclegacy.director.root as any;
    const device = root.device;

    const scene = new Scene('fixture-abc');
    cclegacy.director.runSceneImmediate(scene);
    const renderScene: RenderScene = scene.renderScene!;
    (renderScene as any)._name = 'fixture-abc';

    const m1 = makeMesh([-0.5, -1, -0.5], [0.5, 1, 0.5]);
    const m2 = makeMesh([-0.5, -0.5, -0.5], [0.5, 0.5, 0.5]);

    const nodes: Record<string, Node> = {};
    const renderers: Record<string, MeshRenderer> = {};

    // Registration order follows the manual: A, C, B.
    const createObject = (id: string, mesh: any, x: number): void => {
        const node = new Node(id);
        node.layer = Layers.Enum.DEFAULT;
        scene.addChild(node);
        node.setPosition(new Vec3(x, 0, 0));
        const mr = node.addComponent(MeshRenderer) as MeshRenderer;
        mr.mesh = mesh;
        mr.shadowCastingMode = MeshRenderer.ShadowCastingMode.ON;
        nodes[id] = node;
        renderers[id] = mr;
    };
    createObject('A', m1, 10);
    createObject('C', m2, 1000);
    createObject('B', m1, 20);

    const makeCamera = (name: string, x: number, fovDeg: number): Camera => {
        const camNode = new Node(name);
        camNode.layer = Layers.Enum.DEFAULT;
        scene.addChild(camNode);
        camNode.setPosition(new Vec3(x, 0, 100));
        const cam = new Camera(device);
        cam.initialize({ name, node: camNode, projection: CameraProjection.PERSPECTIVE });
        cam.resize(1, 1);                    // aspect = 1; also marks projection dirty
        cam.fov = (fovDeg * Math.PI) / 180;  // Camera.fov is radians
        cam.nearClip = 1;
        cam.farClip = 500;
        cam.visibility = Layers.Enum.DEFAULT;
        cam.node = camNode;
        camNode.updateWorldTransform();
        cam.update(true);
        return cam;
    };

    const views: Record<string, ViewDef> = {
        Left: { name: 'Left', camera: makeCamera('cam-left', 10, 5), shadow: false },
        Right: { name: 'Right', camera: makeCamera('cam-right', 20, 5), shadow: false },
        Wide: { name: 'Wide', camera: makeCamera('cam-wide', 15, 12), shadow: false },
        Shadow: { name: 'Shadow', camera: makeCamera('cam-shadow', 15, 12), shadow: true },
    };

    const culling = new SceneCulling();
    const pplSceneData = new PipelineSceneData();
    const lg = new LayoutGraphData();

    const idOf = (m: Model): string => {
        for (const id of Object.keys(renderers)) {
            if (renderers[id].model === m) { return id; }
        }
        return `<unknown>`;
    };

    let frameNo = 0;
    const capture = (viewOrder: string[]): StepObs => {
        frameNo += 1;
        renderScene.update(frameNo);

        const rg = new RenderGraph();
        const vertices: Array<{ view: string; v: number }> = [];
        for (const viewName of viewOrder) {
            const def = views[viewName];
            const queue = new RenderQueue(0, PHASE_ID);
            const queueV = rg.addVertex<any>(
                RenderGraphValue.Queue as any, queue, `queue-${viewName}`, '', new RenderData(), true, rg.N,
            );
            const flags = def.shadow ? SceneFlags.SHADOW_CASTER : SceneFlags.OPAQUE;
            const sd = new SceneData(renderScene, def.camera, flags, new LightInfo(), CullingFlags.CAMERA_FRUSTUM, null);
            const sceneV = rg.addVertex<any>(
                RenderGraphValue.Scene as any, sd, `scene-${viewName}`, '', new RenderData(), true, queueV,
            );
            vertices.push({ view: viewName, v: sceneV });
        }

        culling.clear();
        culling.buildRenderQueues(rg, lg, pplSceneData);

        const resultIds: Record<string, number> = {};
        for (const { view, v } of vertices) {
            const q = (culling as any).renderQueueQueryIndex.get(v);
            resultIds[view] = q.frustumCulledResultID;
        }
        const resultUse = new Map<number, number>();
        for (const view of Object.keys(resultIds)) {
            const id = resultIds[view];
            resultUse.set(id, (resultUse.get(id) ?? 0) + 1);
        }

        const out: StepObs = {
            views: {},
            viewOrder: viewOrder.slice(),
            numFrustumCulling: culling.numFrustumCulling,
            numRenderQueues: culling.numRenderQueues,
            models: renderScene.models.length,
            instancing: {},
        };
        for (const { view, v } of vertices) {
            const id = resultIds[view];
            const visible = culling.frustumCullingResults[id].map(idOf);
            out.views[view] = { visible, requestedBy: resultUse.get(id) ?? 0 };

            // instancing queue contents (world X values; only meaningful when passes are instancing)
            const queueID = (culling as any).renderQueueQueryIndex.get(v).renderQueueTarget;
            const queue = culling.renderQueues[queueID];
            const batches: Array<{ count: number; worldX: number[] }> = [];
            for (const ib of queue.opaqueInstancingQueue.instanceBuffers.concat(queue.transparentInstancingQueue.instanceBuffers)) {
                for (const inst of ib.instances) {
                    if (!inst.count) { continue; }
                    const floats = new Float32Array(inst.data.buffer, inst.data.byteOffset, inst.count * inst.stride / 4);
                    const strideF = inst.stride / 4;
                    const xs: number[] = [];
                    for (let n = 0; n < inst.count; n++) { xs.push(floats[n * strideF + 3]); }
                    batches.push({ count: inst.count, worldX: xs });
                }
            }
            out.instancing[view] = batches;
        }
        return out;
    };

    return { scene, renderScene, nodes, renderers, views, capture, culling };
}

describe('S1-02 fixture-abc (W chain: TS SceneCulling)', () => {
    let savedRendering: unknown;
    let fx: ReturnType<typeof makeFixture>;
    const records: any[] = [];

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
        writeRecords();
        cclegacy.rendering = savedRendering;
    });

    beforeEach(() => {
        fx = makeFixture();
    });

    const visibleOf = (obs: StepObs): Record<string, string[]> => {
        const r: Record<string, string[]> = {};
        for (const v of Object.keys(obs.views)) { r[v] = obs.views[v].visible; }
        return r;
    };
    const record = (step: number, desc: string, obs: StepObs, expected: Record<string, string[]>): void => {
        expect(visibleOf(obs)).toEqual(expected);
        records.push({
            schema: 'cocos.s1/1',
            fixture: 'fixture-abc',
            step,
            desc,
            viewOrder: obs.viewOrder,
            views: obs.views,
            counts: {
                models: obs.models,
                frustumQueries: obs.numFrustumCulling,
                queues: obs.numRenderQueues,
            },
        });
    };
    const writeRecords = (): void => {
        const out = process.env.S1_S02_OUT;
        if (out) {
            fs.ensureDirSync(require('path').dirname(out));
            fs.writeFileSync(out, records.map((r) => JSON.stringify(r)).join('\n') + '\n', 'utf8');
        }
    };

    test('C01: multi-view isolation across the 6 steps', () => {
        const order0 = ['Left', 'Right', 'Wide', 'Shadow'];
        const E0 = { Left: ['A'], Right: ['B'], Wide: ['A', 'B'], Shadow: ['A', 'B'] };

        // step 0: first frame, A/B cast shadows
        record(0, 'initial: A and B cast shadows', fx.capture(order0), E0);

        // step 1: change camera execution order
        record(1, 'reordered views', fx.capture(['Wide', 'Left', 'Shadow', 'Right']), E0);

        // step 2: turn off B cast shadow
        fx.renderers.B.shadowCastingMode = MeshRenderer.ShadowCastingMode.OFF;
        record(2, 'B castShadow off', fx.capture(order0), { Left: ['A'], Right: ['B'], Wide: ['A', 'B'], Shadow: ['A'] });

        // step 3: restore B cast shadow and move B out of every frustum
        fx.renderers.B.shadowCastingMode = MeshRenderer.ShadowCastingMode.ON;
        fx.nodes.B.setPosition(new Vec3(200, 0, 0));
        record(3, 'B moved to (200,0,0)', fx.capture(order0), { Left: ['A'], Right: [], Wide: ['A'], Shadow: ['A'] });

        // step 4: move B back, disable A component
        fx.nodes.B.setPosition(new Vec3(20, 0, 0));
        fx.renderers.A.enabled = false;
        record(4, 'A component disabled', fx.capture(order0), { Left: [], Right: ['B'], Wide: ['B'], Shadow: ['B'] });

        // step 5: re-enable A, delete B, create D at B's old position
        fx.renderers.A.enabled = true;
        fx.nodes.B.parent = null;
        fx.nodes.B.destroy();
        {
            const nodeD = new Node('D');
            nodeD.layer = Layers.Enum.DEFAULT;
            fx.scene.addChild(nodeD);
            nodeD.setPosition(new Vec3(20, 0, 0));
            const mrD = nodeD.addComponent(MeshRenderer) as MeshRenderer;
            mrD.mesh = makeMesh([-0.5, -0.5, -0.5], [0.5, 0.5, 0.5]);
            mrD.shadowCastingMode = MeshRenderer.ShadowCastingMode.ON;
            fx.nodes.D = nodeD;
            fx.renderers.D = mrD;
        }
        record(5, 'A re-enabled, B deleted, D created', fx.capture(order0), {
            Left: ['A'], Right: ['D'], Wide: ['A', 'D'], Shadow: ['A', 'D'],
        });
    });

    test('C02: batch order A,B then only A visible (instancing upload: [10,20] then [10])', () => {
        const root = cclegacy.director.root as any;
        const device = root.device;
        const sharedPass: any = (fx.renderers.A.model!.subModels[0].passes[0] as any);
        const savedPass = { phaseID: sharedPass._phaseID, batchingScheme: sharedPass._batchingScheme };
        const savedFeature = device._features[Feature.INSTANCED_ARRAYS];

        try {
            device._features[Feature.INSTANCED_ARRAYS] = true;

            // EmptyDevice + EmptyShader do not surface instanced attributes, so put the default pass of
            // the shared material into the state a real instancing material would have.
            for (const id of ['A', 'B']) {
                const model = fx.renderers[id].model!;
                const subModel: any = model.subModels[0];
                const pass: any = subModel.passes[0];
                pass._phaseID = PHASE_ID;
                pass._batchingScheme = 1; // BatchingSchemes.INSTANCING
                const attrs = ['a_matWorld0', 'a_matWorld1', 'a_matWorld2'].map((name) => ({
                    name, format: Format.RGBA32F, isNormalized: false, isInstanced: true, location: 0,
                }));
                subModel.UpdateInstancedAttributes(attrs as any);
                // EmptyDescriptorSet has no layout indices populated -> getTexture() would return undefined.
                const ds = subModel.descriptorSet as any;
                ds.getTexture = (): any => ({ objectID: 0 });
                model.invalidateLocalData();
            }

            const obsAB = fx.capture(['Wide']);
            expect(obsAB.views.Wide.visible).toEqual(['A', 'B']);
            expect(obsAB.instancing.Wide.length).toBe(1);
            expect(obsAB.instancing.Wide[0].worldX).toEqual([10, 20]);
            records.push({
                schema: 'cocos.s1/1', fixture: 'fixture-abc', case: 'C02', step: 0, desc: 'A,B visible',
                viewOrder: ['Wide'],
                views: { Wide: { visible: obsAB.views.Wide.visible, instances: obsAB.instancing.Wide } },
                counts: { models: obsAB.models, frustumQueries: obsAB.numFrustumCulling, queues: obsAB.numRenderQueues },
            });

            // only A visible
            fx.renderers.B.enabled = false;
            fx.renderers.A.model!.invalidateLocalData();
            const obsA = fx.capture(['Wide']);
            expect(obsA.views.Wide.visible).toEqual(['A']);
            expect(obsA.instancing.Wide.length).toBe(1);
            expect(obsA.instancing.Wide[0].worldX).toEqual([10]);
            records.push({
                schema: 'cocos.s1/1', fixture: 'fixture-abc', case: 'C02', step: 1, desc: 'only A visible',
                viewOrder: ['Wide'],
                views: { Wide: { visible: obsA.views.Wide.visible, instances: obsA.instancing.Wide } },
                counts: { models: obsA.models, frustumQueries: obsA.numFrustumCulling, queues: obsA.numRenderQueues },
            });
        } finally {
            // shared builtin material pass + device feature must be restored for later tests
            sharedPass._phaseID = savedPass.phaseID;
            sharedPass._batchingScheme = savedPass.batchingScheme;
            device._features[Feature.INSTANCED_ARRAYS] = savedFeature;
        }
    });

    test('S1-03 recorder: off/on equivalence, correctness records, performance counters', () => {
        const order = ['Left', 'Right', 'Wide', 'Shadow'];
        const idOf = (entity: unknown): string => {
            for (const id of Object.keys(fx.renderers)) {
                const m = fx.renderers[id].model;
                if (m === entity) { return id; }
                if (m && (m.subModels as unknown[]).indexOf(entity) >= 0) { return id; }
            }
            return '?';
        };
        const viewOf = (key: { camera: unknown }): string => {
            for (const name of Object.keys(fx.views)) {
                if (fx.views[name].camera === key.camera) { return name; }
            }
            return 'unknown';
        };
        const outDir = process.env.S1_S03_OUT;

        // 1) off vs on (performance mode) must produce identical culling results
        const obsOff = fx.capture(order);
        configureBaseline({ mode: BaselineMode.PERFORMANCE, idOf, viewOf });
        beginBaselineFrame(100);
        const obsPerf = fx.capture(order);
        endBaselineFrame();
        expect(obsPerf).toEqual(obsOff);
        const perfFrames = getBaselineFrames();
        expect(perfFrames.length).toBe(1);
        const perf = perfFrames[0];
        expect(perf.counters[BaselineCounter.FrustumQueriesRequested]).toBe(4);
        expect(perf.counters[BaselineCounter.FrustumQueriesExecuted]).toBe(4);
        expect(perf.counters[BaselineCounter.LightQueriesExecuted]).toBe(0);
        expect(perf.counters[BaselineCounter.QueueCount]).toBe(4);
        expect(perf.counters[BaselineCounter.VisibleTotal]).toBe(6);
        expect(perf.counters[BaselineCounter.Models]).toBe(3);
        expect(perf.counters[BaselineCounter.ModelsEnabled]).toBe(3);
        expect(perf.timers[BaselineTimer.SceneUpdate]).toBeGreaterThan(0);
        expect(perf.timers[BaselineTimer.CullTotal]).toBeGreaterThan(0);
        expect(perf.timers[BaselineTimer.CullCollect]).toBeGreaterThan(0);
        expect(perf.timers[BaselineTimer.CullFrustum]).toBeGreaterThan(0);
        expect(perf.timers[BaselineTimer.QueueFill]).toBeGreaterThan(0);
        // Performance mode must not export per-object details.
        expect(perf.queries.length).toBe(0);
        expect(perf.merges.length).toBe(0);
        expect((perf.queues ?? []).length).toBe(0);
        expect((perf.drawCalls ?? []).length).toBe(0);

        // 2) correctness mode: per-query records + unchanged culling results
        resetBaseline();
        configureBaseline({ mode: BaselineMode.CORRECTNESS, idOf, viewOf });
        beginBaselineFrame(200);
        const obsCorrectness = fx.capture(order);
        endBaselineFrame();
        expect(obsCorrectness).toEqual(obsOff);
        const corrFrames = getBaselineFrames();
        expect(corrFrames.length).toBe(1);
        const queries = corrFrames[0].queries;
        expect(queries.length).toBe(4);
        const byView: Record<string, string[]> = {};
        for (const q of queries) { byView[q.view] = q.visible; }
        expect(byView).toEqual({ Left: ['A'], Right: ['B'], Wide: ['A', 'B'], Shadow: ['A', 'B'] });
        for (const q of queries) {
            expect(q.candidates).toBe(3);
            expect(q.requestedBy).toBe(1);
        }

        // 3) instancing: merge records (batch order + worldX) and uploaded bytes
        const device = (cclegacy.director.root as any).device;
        const sharedPass: any = (fx.renderers.A.model!.subModels[0].passes[0] as any);
        const savedPass = { phaseID: sharedPass._phaseID, batchingScheme: sharedPass._batchingScheme };
        const savedFeature = device._features[Feature.INSTANCED_ARRAYS];
        let instFrames: ReturnType<typeof getBaselineFrames> = [];
        try {
            device._features[Feature.INSTANCED_ARRAYS] = true;
            for (const id of ['A', 'B']) {
                const model = fx.renderers[id].model!;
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
            resetBaseline();
            configureBaseline({ mode: BaselineMode.CORRECTNESS | BaselineMode.PERFORMANCE, idOf, viewOf });
            beginBaselineFrame(300);
            const obsInst = fx.capture(['Wide']);
            expect(obsInst.instancing.Wide[0].worldX).toEqual([10, 20]);
            let uploaded = 0;
            fx.culling.uploadInstancing({
                updateBuffer: (_vb: unknown, _data: unknown, size: number): void => { uploaded += size; },
            } as any);
            endBaselineFrame();
            instFrames = getBaselineFrames();
            expect(instFrames.length).toBe(1);
            const instSample = instFrames[0];
            expect(instSample.merges.map((m) => m.id)).toEqual(['A', 'B']);
            expect(instSample.merges.map((m) => m.worldX)).toEqual([10, 20]);
            expect(instSample.counters[BaselineCounter.BatchCount]).toBe(1);
            expect(instSample.counters[BaselineCounter.InstancedValidBytes]).toBe(96);
            expect(instSample.counters[BaselineCounter.InstancedUploadedBytes]).toBe(96);
            expect(uploaded).toBe(96);
            const traceQueue = (instSample.queues ?? []).find((q) => q.view === 'Wide');
            expect(traceQueue).toBeTruthy();
            const traceBatch = traceQueue!.batches[0];
            expect(traceBatch.instances.map((i) => i.id)).toEqual(['A', 'B']);
            expect(traceBatch.instances.map((i) => i.attributes.a_matWorld0[3])).toEqual([10, 20]);
            expect(traceBatch.layout.map((a) => [a.name, a.formatName, a.offset, a.size])).toEqual([
                ['a_matWorld0', 'RGBA32F', 0, 16],
                ['a_matWorld1', 'RGBA32F', 16, 16],
                ['a_matWorld2', 'RGBA32F', 32, 16],
            ]);
            expect(traceBatch.stride).toBe(48);
            expect(traceBatch.instanceCount).toBe(2);
            expect(traceBatch.upload?.validBytes).toBe(96);
            expect(traceBatch.upload?.dataHex.length).toBe(192);
            expect(traceBatch.batchingScheme).toBe(1);
            expect(instSample.drawCalls).toEqual([]);
        } finally {
            sharedPass._phaseID = savedPass.phaseID;
            sharedPass._batchingScheme = savedPass.batchingScheme;
            device._features[Feature.INSTANCED_ARRAYS] = savedFeature;
        }

        // 4) overhead indicator (single run, Jest/JSDOM, indicative only; formal noise -> S1-04)
        const now = (): number => (typeof performance !== 'undefined' ? performance.now() : Date.now());
        resetBaseline();
        let t0 = now();
        for (let i = 0; i < 100; i++) { fx.capture(order); }
        const offMs = (now() - t0) / 100;
        configureBaseline({ mode: BaselineMode.PERFORMANCE, idOf, viewOf });
        t0 = now();
        for (let i = 0; i < 100; i++) {
            beginBaselineFrame(i);
            fx.capture(order);
            endBaselineFrame();
        }
        const onMs = (now() - t0) / 100;
        resetBaseline();
        expect(offMs).toBeGreaterThan(0);
        expect(onMs).toBeGreaterThan(0);

        // evidence files
        if (outDir) {
            fs.ensureDirSync(outDir);
            fs.writeFileSync(`${outDir}/equivalence-off.ndjson`, `${JSON.stringify(obsOff)}\n`, 'utf8');
            fs.writeFileSync(`${outDir}/equivalence-on.ndjson`, `${JSON.stringify(obsPerf)}\n`, 'utf8');
            fs.writeFileSync(`${outDir}/correctness.ndjson`, corrFrames.map((f) => JSON.stringify(f)).join('\n') + '\n', 'utf8');
            fs.writeFileSync(`${outDir}/instancing.ndjson`, instFrames.map((f) => JSON.stringify(f)).join('\n') + '\n', 'utf8');
            fs.writeFileSync(`${outDir}/perf.json`, JSON.stringify({
                timerNames: ['scene_update_ms', 'lights_ms', 'transform_ms', 'ubo_ms', 'lod_ms', 'cull_total_ms',
                    'cull_collect_ms', 'cull_frustum_ms', 'cull_light_ms', 'queue_fill_ms', 'merge_ms', 'upload_ms'],
                counterNames: ['registrations', 'removals', 'models', 'models_enabled', 'transform_checks',
                    'transform_hits', 'ubo_hits', 'frustum_queries_requested', 'frustum_queries_executed',
                    'light_queries_executed', 'queue_count', 'visible_total', 'draw_items', 'batch_count',
                    'instanced_valid_bytes', 'instanced_uploaded_bytes'],
                frame: perf,
            }), 'utf8');
            fs.writeFileSync(`${outDir}/overhead.json`, JSON.stringify({
                note: 'single run, 100 captures each, Jest/JSDOM; indicative only',
                offMsPerFrame: offMs,
                perfOnMsPerFrame: onMs,
                overheadMsPerFrame: onMs - offMs,
            }), 'utf8');
        }
        resetBaseline();
    });

    test('S1-03 rectification trace: shared query requests/queues and per-query draw items', () => {
        const idOf = (entity: unknown): string => {
            for (const id of Object.keys(fx.renderers)) {
                const m = fx.renderers[id].model;
                if (m === entity) { return id; }
                if (m && (m.subModels as unknown[]).indexOf(entity) >= 0) { return id; }
            }
            return '?';
        };
        const viewOf = (key: { camera: unknown }): string => {
            for (const name of Object.keys(fx.views)) {
                if (fx.views[name].camera === key.camera) { return name; }
            }
            return 'unknown';
        };
        const outDir = process.env.S1_S03_OUT;
        const saved: Array<{ pass: any; phaseID: number; batchingScheme: number }> = [];
        try {
            for (const id of ['A', 'B', 'C']) {
                const model = fx.renderers[id].model!;
                for (const subModel of model.subModels) {
                    for (const pass of subModel.passes as any[]) {
                        saved.push({ pass, phaseID: pass._phaseID, batchingScheme: pass._batchingScheme });
                        pass._phaseID = PHASE_ID;
                        pass._batchingScheme = 0;
                    }
                }
            }
            fx.renderScene.update(1);

            const rg = new RenderGraph();
            for (const phase of [PHASE_ID, 1]) {
                const queue = new RenderQueue(0, phase);
                const queueV = rg.addVertex<any>(
                    RenderGraphValue.Queue as any, queue, `rect-queue-${phase}`, '', new RenderData(), true, rg.N,
                );
                rg.addVertex<any>(
                    RenderGraphValue.Scene as any,
                    new SceneData(fx.renderScene, fx.views.Wide.camera, SceneFlags.OPAQUE,
                        new LightInfo(), CullingFlags.CAMERA_FRUSTUM, null),
                    `rect-scene-${phase}`, '', new RenderData(), true, queueV,
                );
            }
            const lg = new LayoutGraphData();
            const pplSceneData = new PipelineSceneData();
            fx.culling.clear();
            fx.culling.buildRenderQueues(rg, lg, pplSceneData);
            expect(fx.culling.frustumCullingResults[0].map(idOf)).toEqual(['A', 'B']);

            resetBaseline();
            configureBaseline({ mode: BaselineMode.CORRECTNESS, idOf, viewOf });
            beginBaselineFrame(400);
            const frame = getBaselineFrames();
            // Re-run the same graph under correctness mode so the trace is actually captured.
            fx.culling.clear();
            fx.culling.buildRenderQueues(rg, lg, pplSceneData);
            endBaselineFrame();
            const frames = getBaselineFrames();
            expect(frame.length).toBe(0);
            expect(frames.length).toBe(1);
            const sample = frames[0];
            expect(sample.queries.length).toBe(1);
            const q = sample.queries[0];
            expect(q.scene).toBe('fixture-abc');
            expect(q.view).toBe('Wide');
            expect(q.requestedBy).toBe(2);
            expect(q.requests!.length).toBe(2);
            expect(q.consumers!.length).toBe(2);
            expect(new Set(q.requests!.map((r) => r.id)).size).toBe(2);
            expect(q.visible).toEqual(['A', 'B']);
            const traceQueues = sample.queues!;
            expect(traceQueues.length).toBe(2);
            expect(traceQueues.map((t) => t.phase).sort()).toEqual(['#0', '#1']);
            const phase0 = traceQueues.find((t) => t.phase === '#0')!;
            expect(phase0.draws.map((d) => d.id)).toEqual(['A', 'B']);
            expect(phase0.draws.map((d) => d.submesh)).toEqual([0, 0]);
            expect(phase0.draws.map((d) => d.pass)).toEqual([0, 0]);
            expect(phase0.draws.map((d) => d.occurrence)).toEqual([0, 0]);
            const phase1 = traceQueues.find((t) => t.phase === '#1')!;
            expect(phase1.draws.length).toBe(0);
            expect(phase0.batches.length).toBe(0);
            expect(phase1.batches.length).toBe(0);
            if (outDir) {
                fs.ensureDirSync(outDir);
                fs.writeFileSync(`${outDir}/trace.ndjson`, `${JSON.stringify(sample)}\n`, 'utf8');
            }
        } finally {
            for (const s of saved) {
                s.pass._phaseID = s.phaseID;
                s.pass._batchingScheme = s.batchingScheme;
            }
            resetBaseline();
        }
    });

    test('S1-03 multi-view instanced sample (for comparator wrong-view fault)', () => {
        const idOf = (entity: unknown): string => {
            for (const id of Object.keys(fx.renderers)) {
                const m = fx.renderers[id].model;
                if (m === entity) { return id; }
                if (m && (m.subModels as unknown[]).indexOf(entity) >= 0) { return id; }
            }
            return '?';
        };
        const viewOf = (key: { camera: unknown }): string => {
            for (const name of Object.keys(fx.views)) {
                if (fx.views[name].camera === key.camera) { return name; }
            }
            return 'unknown';
        };
        const outDir = process.env.S1_S03_OUT;
        const device = (cclegacy.director.root as any).device;
        const savedFeatures = device._features[Feature.INSTANCED_ARRAYS];
        const savedPasses: Array<{ pass: any; phaseID: number; batchingScheme: number }> = [];
        try {
            device._features[Feature.INSTANCED_ARRAYS] = true;
            for (const id of ['A', 'B']) {
                const model = fx.renderers[id].model!;
                const subModel: any = model.subModels[0];
                const pass: any = subModel.passes[0];
                savedPasses.push({ pass, phaseID: pass._phaseID, batchingScheme: pass._batchingScheme });
                pass._phaseID = PHASE_ID;
                pass._batchingScheme = 1;
                const attrs = ['a_matWorld0', 'a_matWorld1', 'a_matWorld2'].map((name) => ({
                    name, format: Format.RGBA32F, isNormalized: false, isInstanced: true, location: 0,
                }));
                subModel.UpdateInstancedAttributes(attrs as any);
                (subModel.descriptorSet as any).getTexture = (): any => ({ objectID: 0 });
                model.invalidateLocalData();
            }
            fx.renderScene.update(1);

            const rg = new RenderGraph();
            for (const viewName of ['Left', 'Wide']) {
                const queue = new RenderQueue(0, PHASE_ID);
                const queueV = rg.addVertex<any>(
                    RenderGraphValue.Queue as any, queue, `mv-queue-${viewName}`, '', new RenderData(), true, rg.N,
                );
                rg.addVertex<any>(
                    RenderGraphValue.Scene as any,
                    new SceneData(fx.renderScene, fx.views[viewName].camera, SceneFlags.OPAQUE,
                        new LightInfo(), CullingFlags.CAMERA_FRUSTUM, null),
                    `mv-scene-${viewName}`, '', new RenderData(), true, queueV,
                );
            }
            const lg = new LayoutGraphData();
            const pplSceneData = new PipelineSceneData();

            resetBaseline();
            configureBaseline({ mode: BaselineMode.CORRECTNESS, idOf, viewOf });
            beginBaselineFrame(500);
            fx.culling.clear();
            fx.culling.buildRenderQueues(rg, lg, pplSceneData);
            fx.culling.uploadInstancing({
                updateBuffer: (): void => {},
            } as any);
            endBaselineFrame();
            const frames = getBaselineFrames();
            expect(frames.length).toBe(1);
            const sample = frames[0];
            expect(sample.queries.map((q) => q.view).sort()).toEqual(['Left', 'Wide']);
            const wide = sample.queries.find((q) => q.view === 'Wide')!;
            const left = sample.queries.find((q) => q.view === 'Left')!;
            expect(wide.visible).toEqual(['A', 'B']);
            expect(left.visible).toEqual(['A']);
            expect(wide.consumers!.length).toBe(1);
            expect(left.consumers!.length).toBe(1);
            const wideQueue = sample.queues!.find((q) => q.id === wide.consumers![0])!;
            const leftQueue = sample.queues!.find((q) => q.id === left.consumers![0])!;
            expect(wideQueue.batches.length).toBe(1);
            expect(leftQueue.batches.length).toBe(1);
            expect(wideQueue.batches[0].instances.map((i) => i.id)).toEqual(['A', 'B']);
            expect(leftQueue.batches[0].instances.map((i) => i.id)).toEqual(['A']);
            expect(wideQueue.batches[0].upload?.validBytes).toBe(96);
            expect(leftQueue.batches[0].upload?.validBytes).toBe(48);
            if (outDir) {
                fs.ensureDirSync(outDir);
                fs.writeFileSync(`${outDir}/multi-view-instancing.ndjson`, `${JSON.stringify(sample)}\n`, 'utf8');
            }
        } finally {
            for (const s of savedPasses) {
                s.pass._phaseID = s.phaseID;
                s.pass._batchingScheme = s.batchingScheme;
            }
            device._features[Feature.INSTANCED_ARRAYS] = savedFeatures;
            resetBaseline();
        }
    });
});

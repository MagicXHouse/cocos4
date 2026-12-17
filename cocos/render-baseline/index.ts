/*
 Copyright (c) 2026 Xiamen Yaji Software Co., Ltd.

 https://www.cocos.com/

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated engine source code (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 of the Software, and to permit persons to whom the Software is furnished to do so,
 subject to the following conditions:

 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
*/

/**
 * S1 render baseline recorder (independent module, **off by default**).
 *
 * Purpose: collect reproducible, mutually-exclusive timings / counters (performance mode) and
 * per-query visible lists + instancing batch order (correctness mode) without changing the
 * behavior of the culling / queue path when disabled.
 *
 * Shape follows the `thermal` feature module: a standalone unit selected by a feature in
 * `cc.config.json` and reachable via `exports/render-baseline.ts`. Engine files only call
 * `baseline*` hook functions, each a one-line early-out when the module is off.
 *
 * The module has **no runtime imports** from the engine; hooks receive plain references and read
 * them structurally, so removing this folder plus its hook lines is a complete revert.
 *
 * Sample building (`beginBaselineFrame` / `endBaselineFrame`) is driven by the harness (test or
 * native app). The engine hooks only accumulate into the current frame.
 */

export const enum BaselineMode {
    OFF = 0,
    CORRECTNESS = 1,
    PERFORMANCE = 2,
}

/** Timer slots (accumulated per frame, milliseconds). Parents/children must not be summed. */
export const enum BaselineTimer {
    SceneUpdate = 0,
    Lights,
    Transform,
    Ubo,
    Lod,
    CullTotal,
    CullCollect,
    CullFrustum,
    CullLight,
    QueueFill,
    Merge,
    Upload,
    COUNT,
}

export const BASELINE_TIMER_NAMES: readonly string[] = [
    'scene_update_ms',
    'lights_ms',
    'transform_ms',
    'ubo_ms',
    'lod_ms',
    'cull_total_ms',
    'cull_collect_ms',
    'cull_frustum_ms',
    'cull_light_ms',
    'queue_fill_ms',
    'merge_ms',
    'upload_ms',
];

/** Which timer contains which (only for the report; never add parent + child). */
export const BASELINE_TIMER_PARENT: ReadonlyArray<number> = [
    -1,                       // SceneUpdate
    BaselineTimer.SceneUpdate, // Lights
    BaselineTimer.SceneUpdate, // Transform
    BaselineTimer.SceneUpdate, // Ubo
    BaselineTimer.SceneUpdate, // Lod
    -1,                       // CullTotal
    BaselineTimer.CullTotal,  // CullCollect
    BaselineTimer.CullTotal,  // CullFrustum
    BaselineTimer.CullTotal,  // CullLight
    BaselineTimer.CullTotal,  // QueueFill
    BaselineTimer.QueueFill,  // Merge
    -1,                       // Upload (no parent on TS side yet)
];

/** Counter slots (per frame, uint counts / byte counts). */
export const enum BaselineCounter {
    Registrations = 0,
    Removals,
    Models,
    ModelsEnabled,
    TransformChecks,
    TransformHits,
    UboHits,
    FrustumQueriesRequested,
    FrustumQueriesExecuted,
    LightQueriesExecuted,
    QueueCount,
    VisibleTotal,
    DrawItems,
    BatchCount,
    InstancedValidBytes,
    InstancedUploadedBytes,
    COUNT,
}

export const BASELINE_COUNTER_NAMES: readonly string[] = [
    'registrations',
    'removals',
    'models',
    'models_enabled',
    'transform_checks',
    'transform_hits',
    'ubo_hits',
    'frustum_queries_requested',
    'frustum_queries_executed',
    'light_queries_executed',
    'queue_count',
    'visible_total',
    'draw_items',
    'batch_count',
    'instanced_valid_bytes',
    'instanced_uploaded_bytes',
];

export interface BaselineQueryKey {
    camera: unknown;
    light: unknown;
    lightLevel: number;
    castShadow: boolean;
    probe: unknown;
}

export interface BaselineRequestRecord {
    id: string;
    phase: string;
    sceneFlags: number;
    cullingFlags: number;
    queue: string;
}

export interface BaselineTraceAttribute {
    name: string;
    format: number;
    formatName: string;
    offset: number;
    size: number;
    count: number;
    type: string;
    isNormalized: boolean;
    location: number;
}

export interface BaselineTraceInstance {
    slot: number;
    id: string;
    attributes: Record<string, number[]>;
}

export interface BaselineTraceUpload {
    validBytes: number;
    count: number;
    stride: number;
    dataHex: string;
    captured: boolean;
}

export interface BaselineTraceBatch {
    id: string;
    bucket: string;
    phase: string;
    pass: number;
    submesh: number;
    order: number;
    program: string;
    shader: string;
    defines: Record<string, string | number | boolean>;
    passID: number;
    phaseID: number;
    batchingScheme: number;
    stride: number;
    instanceCount: number;
    layout: BaselineTraceAttribute[];
    instances: BaselineTraceInstance[];
    upload: BaselineTraceUpload | null;
}

export interface BaselineTraceDraw {
    id: string;
    bucket: string;
    phase: string;
    submesh: number;
    pass: number;
    occurrence: number;
    order: number;
    program: string;
    passID: number;
    phaseID: number;
    batchingScheme: number;
}

export interface BaselineTraceQueue {
    id: string;
    query: string;
    view: string;
    phase: string;
    sceneFlags: number;
    lightBounds: string | null;
    requests: string[];
    draws: BaselineTraceDraw[];
    batches: BaselineTraceBatch[];
}

export interface BaselineQueryRecord {
    /** stable query id (derived from view/scene/filters + occurrence) */
    id?: string;
    scene?: string;
    view: string;
    query: string;
    light?: string | null;
    lightLevel?: number;
    castShadow?: boolean;
    probe?: string | null;
    probePass?: boolean;
    requestedBy: number;
    candidates: number;
    visible: string[];
    requests?: BaselineRequestRecord[];
    consumers?: string[];
}

export interface BaselineMergeRecord {
    id: string;
    pass: number;
    worldX: number;
}

export interface BaselineMembership {
    additions: number;
    removals: number;
    /** Ordered hooks, including same-scene refreshes. Only for correctness runs with an ID resolver. */
    events?: { id: string; added: boolean; logical: boolean }[];
}

export interface BaselineFrameSample {
    frame: number;
    /** length == BaselineTimer.COUNT (ms) */
    timers: number[];
    /** length == BaselineCounter.COUNT (count / bytes) */
    counters: number[];
    /** Separate from the fixed legacy counter slots. Absent in older samples. */
    membership?: BaselineMembership;
    queries: BaselineQueryRecord[];
    merges: BaselineMergeRecord[];
    /** correctness mode only: ordered consumer queues with draws + final instancing batches */
    queues?: BaselineTraceQueue[];
    /** correctness mode only: actual draw bindings (Native) */
    drawCalls?: unknown[];
}

export interface BaselineOptions {
    /** Bit mask of BaselineMode. 0 / omitted = OFF. */
    mode?: number;
    /** Maps a Model or SubModel reference to a logical id. Correctness mode only. */
    idOf?: (entity: unknown) => string;
    /** Maps the culling key to a view name. Correctness mode only. */
    viewOf?: (key: BaselineQueryKey) => string;
    /** Max frames kept in memory; older samples are dropped past this (default 1200). */
    maxFrames?: number;
    /**
     * Performance mode detail switch (default true).
     * When false, per-model Transform/Ubo timers, per-merge Merge timers and their per-model
     * counters are skipped while the frame/SenceUpdate/Cull/QueueFill/Upload timers and
     * aggregate counters remain active. This keeps activation overhead measurable but much lower
     * for three-group experiments; correctness mode is unaffected.
     */
    detail?: boolean;
}

let _mode = 0;
let _idOf: ((entity: unknown) => string) | null = null;
let _viewOf: ((key: BaselineQueryKey) => string) | null = null;
let _maxFrames = 1200;
let _detailPerformance = true;
let _frame = -1;
let _membership: BaselineMembership | undefined;
let _refreshingModel: unknown = null;
const _timers = new Float64Array(BaselineTimer.COUNT);
const _counters = new Float64Array(BaselineCounter.COUNT);
let _queries: BaselineQueryRecord[] = [];
let _merges: BaselineMergeRecord[] = [];
let _queues: BaselineTraceQueue[] = [];
let _drawCalls: unknown[] = [];
const _requestedBy = new Map<number, number>();
const _queryById = new Map<number, BaselineQueryRecord>();
const _instanceMeta = new Map<unknown, {
    ids: string[];
    layout: BaselineTraceAttribute[];
    stride: number;
    passIdx: number;
    subMeshIdx: number;
    program: string;
    shader: string;
    defines: Record<string, string | number | boolean>;
    passID: number;
    phaseID: number;
    batchingScheme: number;
}>();
const _pendingUploads = new Map<unknown, { data: Uint8Array; count: number; stride: number }>();
const _batchByInstance = new Map<unknown, BaselineTraceBatch>();
const _querySig = new Map<string, number>();
const _queueSig = new Map<string, number>();
const _requestSig = new Map<string, number>();
const _frames: BaselineFrameSample[] = [];

function _now (): number {
    if (typeof performance !== 'undefined' && typeof performance.now === 'function') {
        return performance.now();
    }
    return Date.now();
}

function _stableName (obj: any): string | null {
    if (!obj) { return null; }
    if (typeof obj === 'string') { return obj; }
    return obj.node?.name ?? obj.name ?? obj.camera?.name ?? obj.constructor?.name ?? null;
}

function _phaseLabel (lg: any, phaseID: number): string {
    if (lg && typeof lg.getName === 'function') {
        try {
            const name = lg.getName(phaseID);
            if (typeof name === 'string' && name.length > 0) { return name; }
        } catch (e) { /* out-of-range layout handles */ }
    }
    return `#${phaseID}`;
}

function _bytesToHex (data: ArrayLike<number>): string {
    let out = '';
    for (let i = 0; i < data.length; i++) { out += (data[i] < 16 ? '0' : '') + data[i].toString(16); }
    return out;
}

function _decodeAttributes (data: Uint8Array, stride: number, slot: number, layout: BaselineTraceAttribute[]): Record<string, number[]> {
    const out: Record<string, number[]> = {};
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    for (const a of layout) {
        const vals: number[] = [];
        const base = slot * stride + a.offset;
        const componentBytes = a.count > 0 ? Math.floor(a.size / a.count) : 0;
        if (componentBytes === 4 && (a.type === 'float' || a.type === 'uint' || a.type === 'int')) {
            for (let i = 0; i < a.count; i++) {
                const p = base + i * 4;
                if (p + 4 > data.byteLength) { break; }
                if (a.type === 'float') { vals.push(view.getFloat32(p, true)); }
                else if (a.type === 'uint') { vals.push(view.getUint32(p, true)); }
                else { vals.push(view.getInt32(p, true)); }
            }
        }
        out[a.name] = vals;
    }
    return out;
}

function _applyUpload (item: unknown, batch: BaselineTraceBatch, data: Uint8Array, count: number, stride: number): void {
    const meta = _instanceMeta.get(item);
    batch.instanceCount = count;
    batch.stride = stride;
    const validBytes = count * stride;
    batch.upload = {
        validBytes,
        count,
        stride,
        dataHex: _bytesToHex(data.subarray(0, Math.min(validBytes, data.byteLength))),
        captured: true,
    };
    const instances: BaselineTraceInstance[] = [];
    for (let slot = 0; slot < count; slot++) {
        instances.push({
            slot,
            id: meta?.ids?.[slot] ?? '',
            attributes: _decodeAttributes(data, stride, slot, meta?.layout ?? []),
        });
    }
    batch.instances = instances;
}

/** Configure the recorder and reset all collected data. Mode defaults to OFF. */
export function configureBaseline (options: BaselineOptions = {}): void {
    resetBaseline();
    _mode = options.mode ?? BaselineMode.OFF;
    _idOf = options.idOf ?? null;
    _viewOf = options.viewOf ?? null;
    _maxFrames = options.maxFrames ?? 1200;
    _detailPerformance = options.detail !== false;
}

/** Return to the default state: OFF, no data, no resolvers. */
export function resetBaseline (): void {
    _mode = BaselineMode.OFF;
    _idOf = null;
    _viewOf = null;
    _maxFrames = 1200;
    _detailPerformance = true;
    _frame = -1;
    _membership = undefined;
    _refreshingModel = null;
    _timers.fill(0);
    _counters.fill(0);
    _queries = [];
    _merges = [];
    _queues = [];
    _drawCalls = [];
    _requestedBy.clear();
    _queryById.clear();
    _instanceMeta.clear();
    _pendingUploads.clear();
    _batchByInstance.clear();
    _querySig.clear();
    _queueSig.clear();
    _requestSig.clear();
    _frames.length = 0;
}

export function isBaselineEnabled (): boolean {
    return _mode !== BaselineMode.OFF;
}

/** True when performance mode includes per-model/per-merge detail timers. */
export function isBaselinePerformanceDetailEnabled (): boolean {
    return _detailPerformance;
}

export function getBaselineMode (): number {
    return _mode;
}

/** True only while CORRECTNESS collection is enabled (used to gate expensive trace extraction). */
export function isBaselineCorrectnessEnabled (): boolean {
    return (_mode & BaselineMode.CORRECTNESS) !== 0;
}

export function beginBaselineFrame (frame: number): void {
    if (_mode === BaselineMode.OFF) { return; }
    _frame = frame;
    _membership = { additions: 0, removals: 0 };
    if (isBaselineCorrectnessEnabled() && _idOf) { _membership.events = []; }
    _timers.fill(0);
    _counters.fill(0);
    _queries.length = 0;
    _merges.length = 0;
    _queues.length = 0;
    _drawCalls.length = 0;
    _requestedBy.clear();
    _queryById.clear();
    _instanceMeta.clear();
    _pendingUploads.clear();
    _batchByInstance.clear();
    _querySig.clear();
    _queueSig.clear();
    _requestSig.clear();
}

export function endBaselineFrame (): void {
    if (_mode === BaselineMode.OFF) { return; }
    const correctness = (_mode & BaselineMode.CORRECTNESS) !== 0;
    const sample: BaselineFrameSample = {
        frame: _frame,
        timers: Array.from(_timers),
        counters: Array.from(_counters),
        membership: _membership,
        queries: correctness ? _queries.slice() : [],
        merges: correctness ? _merges.slice() : [],
        queues: correctness ? _queues.slice() : [],
        drawCalls: correctness ? _drawCalls.slice() : [],
    };
    _membership = undefined;
    if (_frames.length < _maxFrames) {
        _frames.push(sample);
    }
}

export function getBaselineFrames (): BaselineFrameSample[] {
    return _frames.slice();
}

/** Serialize frames to one JSON string per frame (caller decides where to write). */
export function formatBaselineFrames (): string[] {
    return _frames.map((f) => JSON.stringify(f));
}

// ---------------------------------------------------------------------------
// Timer / counter hooks (performance mode only)
// ---------------------------------------------------------------------------

/** Start a timer. Returns 0 when performance collection is off (so end() is also skipped). */
export function baselineTimeStart (slot: BaselineTimer): number {
    if ((_mode & BaselineMode.PERFORMANCE) === 0) { return 0; }
    if (!_detailPerformance
        && (slot === BaselineTimer.Transform || slot === BaselineTimer.Ubo || slot === BaselineTimer.Merge)) {
        return 0;
    }
    return _now();
}

export function baselineTimeEnd (slot: BaselineTimer, start: number): void {
    if (start > 0) {
        _timers[slot] += _now() - start;
    }
}

export function baselineCount (counter: BaselineCounter, n = 1): void {
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        if (!_detailPerformance
            && (counter === BaselineCounter.ModelsEnabled || counter === BaselineCounter.TransformChecks
                || counter === BaselineCounter.TransformHits || counter === BaselineCounter.UboHits)) {
            return;
        }
        _counters[counter] += n;
    }
}

/** Scope a MeshRenderer's synchronous refresh to that model only. Restore in finally. */
export function baselineBeginRefresh (model: unknown): unknown {
    const previous = _refreshingModel;
    if (_membership) { _refreshingModel = model; }
    return previous;
}

export function baselineEndRefresh (previous: unknown): void {
    _refreshingModel = previous;
}

/** Observe successful hooks. Membership before the operation also covers objects present before capture. */
export function baselineRecordMembership (model: unknown, wasPresent: boolean, present: boolean): void {
    if (!_membership) { return; }
    const logical = wasPresent !== present && model !== _refreshingModel;
    if (logical) {
        if (present) { ++_membership.additions; } else { ++_membership.removals; }
    }
    if (_membership.events && _idOf) {
        _membership.events.push({ id: _idOf(model), added: present, logical });
    }
}

// ---------------------------------------------------------------------------
// Correctness hooks
// ---------------------------------------------------------------------------

/** One Scene vertex references a frustum culling result (called from collectCullingQueries). */
export function baselineRequestQuery (resultId: number): void {
    if (_mode === BaselineMode.OFF) { return; }
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        _counters[BaselineCounter.FrustumQueriesRequested] += 1;
    }
    if ((_mode & BaselineMode.CORRECTNESS) !== 0) {
        _requestedBy.set(resultId, (_requestedBy.get(resultId) ?? 0) + 1);
    }
}

/**
 * One frustum query executed. `key` is the engine's culling key object (duck-typed:
 * `sceneData.camera`, `sceneData.light.light/level/probe`, `castShadows`).
 */
export function baselineRecordQuery (resultId: number, visible: unknown[], candidates: number, key: unknown): void {
    if ((_mode & BaselineMode.CORRECTNESS) === 0) { return; }
    const k = key as { sceneData?: any; castShadows?: boolean } | null;
    const sceneData = k?.sceneData;
    const light = sceneData?.light?.light ?? null;
    const probe = sceneData?.light?.probe ?? null;
    const info: BaselineQueryKey = {
        camera: sceneData?.camera ?? null,
        light,
        lightLevel: sceneData?.light?.level ?? 0,
        castShadow: !!k?.castShadows,
        probe,
    };
    const view = _viewOf ? _viewOf(info) : 'unknown';
    const visibleIds = visible.map((m) => (_idOf ? _idOf(m) : String(m)));
    const rec: BaselineQueryRecord = {
        scene: sceneData?.scene?.name ?? 'unknown',
        view,
        query: 'camera-frustum',
        light: light ? _stableName(light) : null,
        lightLevel: info.lightLevel,
        castShadow: info.castShadow,
        probe: probe ? _stableName(probe) : null,
        probePass: false,
        requestedBy: _requestedBy.get(resultId) ?? 0,
        candidates,
        visible: visibleIds,
        requests: [],
        consumers: [],
    };
    _queries.push(rec);
    _queryById.set(resultId, rec);
}

/** One instancing merge (called from RenderInstancingQueue.add). */
export function baselineRecordMerge (subModel: unknown, passIdx: number): void {
    if ((_mode & BaselineMode.CORRECTNESS) === 0) { return; }
    const sm = subModel as any;
    let worldX = Number.NaN;
    const idx = sm?.instancedWorldMatrixIndex;
    const views = sm?.instancedAttributeBlock?.views;
    if (typeof idx === 'number' && idx >= 0 && views && views[idx]) {
        worldX = views[idx][3];
    }
    _merges.push({
        id: _idOf ? _idOf(subModel) : String(subModel),
        pass: passIdx,
        worldX,
    });
}

/** One instance slot was appended to an InstancedItem (called from InstancedBuffer.merge). */
export function baselineRecordInstanceSlot (
    item: unknown,
    subModel: unknown,
    passIdx: number,
    subMeshIdx: number,
    slot: number,
    layout: BaselineTraceAttribute[],
    stride: number,
): void {
    if ((_mode & BaselineMode.CORRECTNESS) === 0) { return; }
    const sm = subModel as any;
    let meta = _instanceMeta.get(item);
    if (!meta) {
        const pass = sm?.passes?.[passIdx];
        const shader = sm?.shaders?.[passIdx];
        meta = {
            ids: [],
            layout,
            stride,
            passIdx,
            subMeshIdx,
            program: pass?.program ?? '',
            shader: (shader as any)?.name ?? '',
            defines: pass?.defines ? { ...pass.defines } : {},
            passID: pass?.passID ?? -1,
            phaseID: pass?.phaseID ?? -1,
            batchingScheme: pass?.batchingScheme ?? -1,
        };
        _instanceMeta.set(item, meta);
    }
    meta.ids[slot] = _idOf ? _idOf(subModel) : String(subModel);
}

/** Bytes actually handed to CommandBuffer.updateBuffer for an InstancedItem. */
export function baselineRecordInstanceUpload (item: unknown, count: number, stride: number, data: Uint8Array): void {
    if ((_mode & BaselineMode.CORRECTNESS) === 0) { return; }
    const copy = data.slice(0, count * stride);
    _pendingUploads.set(item, { data: copy, count, stride });
    const batch = _batchByInstance.get(item);
    if (batch) { _applyUpload(item, batch, copy, count, stride); }
}

/** Bytes handed to the instance vertex buffer upload (called from InstancedBuffer.uploadBuffers). */
export function baselineRecordUpload (bytes: number): void {
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        _counters[BaselineCounter.InstancedValidBytes] += bytes;
        _counters[BaselineCounter.InstancedUploadedBytes] += bytes;
    }
}

function _buildTrace (c: any): void {
    const rg = c?.renderGraph;
    const lg = c?.layoutGraph;
    for (const q of _queries) {
        if (!q.requests) { q.requests = []; }
        if (!q.consumers) { q.consumers = []; }
        const sig = `q:${q.scene ?? 'unknown'}|${q.view}|${q.query}|light:${q.light ?? '-'}`
            + `|level:${q.lightLevel ?? 0}|shadow:${q.castShadow ? 1 : 0}|probe:${q.probe ?? '-'}|probePass:${q.probePass ? 1 : 0}`;
        const occ = _querySig.get(sig) ?? 0;
        _querySig.set(sig, occ + 1);
        q.id = `${sig}#${occ}`;
    }

    const index = c?.renderQueueQueryIndex;
    const queueByTarget = new Map<number, BaselineTraceQueue>();
    if (index && typeof index.forEach === 'function') {
        index.forEach((rq: any, vertex: number): void => {
            const q = _queryById.get(rq.frustumCulledResultID);
            if (!q || !q.id) { return; }
            const queueVertex = rg?.getParent ? rg.getParent(vertex) : -1;
            const queueGraph = queueVertex >= 0 && rg?.j ? rg.j(queueVertex) : null;
            const phaseID = queueGraph?.phaseID ?? -1;
            const phase = _phaseLabel(lg, phaseID);
            const sceneData = rg?.j ? rg.j(vertex) : null;
            const sceneFlags = Number(sceneData?.flags ?? 0);
            const cullingFlags = Number(sceneData?.cullingFlags ?? 0);
            const lightBounds = sceneData?.shadingLight ? _stableName(sceneData.shadingLight) : null;
            const target = rq.renderQueueTarget;
            let qrec = queueByTarget.get(target);
            if (!qrec) {
                const base = `queue:${q.id}|phase:${phase}|flags:${sceneFlags}|lightBounds:${lightBounds ?? '-'}`;
                const occ = _queueSig.get(base) ?? 0;
                _queueSig.set(base, occ + 1);
                qrec = {
                    id: `${base}#${occ}`, query: q.id, view: q.view, phase, sceneFlags,
                    lightBounds, requests: [], draws: [], batches: [],
                };
                queueByTarget.set(target, qrec);
                _queues.push(qrec);
                if (!q.consumers!.includes(qrec.id)) { q.consumers!.push(qrec.id); }
            }
            const rbase = `req:${q.id}|phase:${phase}|flags:${sceneFlags}|culling:${cullingFlags}|queue:${qrec.id}`;
            const rocc = _requestSig.get(rbase) ?? 0;
            _requestSig.set(rbase, rocc + 1);
            const rid = `${rbase}#${rocc}`;
            q.requests!.push({ id: rid, phase, sceneFlags, cullingFlags, queue: qrec.id });
            qrec.requests.push(rid);
        });
    }

    for (const [target, qrec] of queueByTarget) {
        const queue = c?.renderQueues?.[target];
        if (!queue) { continue; }
        qrec.sceneFlags = Number(queue.sceneFlags ?? qrec.sceneFlags);
        const drawOccurrence = new Map<string, number>();
        let order = 0;
        const buckets: Array<[string, any, any]> = [
            ['opaque', queue.opaqueQueue, queue.opaqueInstancingQueue],
            ['transparent', queue.transparentQueue, queue.transparentInstancingQueue],
        ];
        for (const [bucket, drawQueue, instQueue] of buckets) {
            for (const inst of (drawQueue?.instances ?? [])) {
                const sm = inst?.subModel;
                if (!sm) { continue; }
                const drawId = _idOf ? _idOf(sm) : String(sm);
                const submesh = inst.subModelIndex ?? -1;
                const passIdx = inst.passIndex ?? 0;
                const pass = sm.passes?.[passIdx];
                const key = `${bucket}|${drawId}|${submesh}|${passIdx}`;
                const occ = drawOccurrence.get(key) ?? 0;
                drawOccurrence.set(key, occ + 1);
                qrec.draws.push({
                    id: drawId, bucket, phase: qrec.phase, submesh, pass: passIdx, occurrence: occ, order: order++,
                    program: pass?.program ?? '', passID: pass?.passID ?? -1, phaseID: pass?.phaseID ?? -1,
                    batchingScheme: pass?.batchingScheme ?? -1,
                });
            }
            const batchOccurrence = new Map<number, number>();
            for (const ib of (instQueue?.instanceBuffers ?? [])) {
                for (const item of (ib?.instances ?? [])) {
                    if (!item || !item.count) { continue; }
                    const meta = _instanceMeta.get(item);
                    const passIdx = meta?.passIdx ?? 0;
                    const bo = batchOccurrence.get(passIdx) ?? 0;
                    batchOccurrence.set(passIdx, bo + 1);
                    const batchId = `batch:${qrec.id}|${bucket}|pass:${passIdx}|#${bo}`;
                    const layout = meta?.layout ?? [];
                    const instances: BaselineTraceInstance[] = [];
                    for (let slot = 0; slot < item.count; slot++) {
                        instances.push({ slot, id: meta?.ids?.[slot] ?? '', attributes: {} });
                    }
                    const batch: BaselineTraceBatch = {
                        id: batchId, bucket, phase: qrec.phase, pass: passIdx,
                        submesh: meta?.subMeshIdx ?? -1, order: qrec.batches.length,
                        program: meta?.program ?? ib?.pass?.program ?? '',
                        shader: meta?.shader ?? (item.shader as any)?.name ?? '',
                        defines: meta?.defines ?? {},
                        passID: meta?.passID ?? ib?.pass?.passID ?? -1,
                        phaseID: meta?.phaseID ?? ib?.pass?.phaseID ?? -1,
                        batchingScheme: meta?.batchingScheme ?? ib?.pass?.batchingScheme ?? -1,
                        stride: item.stride ?? meta?.stride ?? 0,
                        instanceCount: item.count,
                        layout,
                        instances,
                        upload: null,
                    };
                    qrec.batches.push(batch);
                    _batchByInstance.set(item, batch);
                    const pending = _pendingUploads.get(item);
                    if (pending) { _applyUpload(item, batch, pending.data, pending.count, pending.stride); }
                }
            }
        }
    }
}

/** Snapshot of query/queue counts taken at the end of SceneCulling.buildRenderQueues. */
export function baselineAfterCulling (culling: unknown): void {
    if (_mode === BaselineMode.OFF) { return; }
    const c = culling as any;
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        const frameResults = c?.frustumCullingResults ?? [];
        const numFrustum = c?.numFrustumCulling ?? 0;
        const numLight = c?.numLightBoundsCulling ?? 0;
        const numQueues = c?.numRenderQueues ?? 0;
        let visibleTotal = 0;
        for (let i = 0; i < numFrustum && i < frameResults.length; i++) {
            visibleTotal += frameResults[i]?.length ?? 0;
        }
        let drawItems = 0;
        let batchCount = 0;
        const queues = c?.renderQueues ?? [];
        for (let q = 0; q < numQueues && q < queues.length; q++) {
            const qq = queues[q];
            if (!qq) { continue; }
            drawItems += (qq.opaqueQueue?.instances?.length ?? 0) + (qq.transparentQueue?.instances?.length ?? 0);
            const instancingQueues = [qq.opaqueInstancingQueue, qq.transparentInstancingQueue];
            for (const iq of instancingQueues) {
                const buffers = iq?.instanceBuffers ?? [];
                for (const ib of buffers) {
                    for (const inst of ib?.instances ?? []) {
                        if (inst && inst.count > 0) {
                            batchCount += 1;
                            drawItems += inst.count;
                        }
                    }
                }
            }
        }
        _counters[BaselineCounter.FrustumQueriesExecuted] += numFrustum;
        _counters[BaselineCounter.LightQueriesExecuted] += numLight;
        _counters[BaselineCounter.QueueCount] += numQueues;
        _counters[BaselineCounter.VisibleTotal] += visibleTotal;
        _counters[BaselineCounter.DrawItems] += drawItems;
        _counters[BaselineCounter.BatchCount] += batchCount;
    }
    if ((_mode & BaselineMode.CORRECTNESS) !== 0) {
        _buildTrace(c);
    }
}

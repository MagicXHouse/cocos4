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

export interface BaselineQueryRecord {
    view: string;
    query: string;
    requestedBy: number;
    candidates: number;
    visible: string[];
}

export interface BaselineMergeRecord {
    id: string;
    pass: number;
    worldX: number;
}

export interface BaselineFrameSample {
    frame: number;
    /** length == BaselineTimer.COUNT (ms) */
    timers: number[];
    /** length == BaselineCounter.COUNT (count / bytes) */
    counters: number[];
    queries: BaselineQueryRecord[];
    merges: BaselineMergeRecord[];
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
}

let _mode = 0;
let _idOf: ((entity: unknown) => string) | null = null;
let _viewOf: ((key: BaselineQueryKey) => string) | null = null;
let _maxFrames = 1200;
let _frame = -1;
const _timers = new Float64Array(BaselineTimer.COUNT);
const _counters = new Float64Array(BaselineCounter.COUNT);
let _queries: BaselineQueryRecord[] = [];
let _merges: BaselineMergeRecord[] = [];
const _requestedBy = new Map<number, number>();
const _frames: BaselineFrameSample[] = [];

function _now (): number {
    if (typeof performance !== 'undefined' && typeof performance.now === 'function') {
        return performance.now();
    }
    return Date.now();
}

/** Configure the recorder and reset all collected data. Mode defaults to OFF. */
export function configureBaseline (options: BaselineOptions = {}): void {
    resetBaseline();
    _mode = options.mode ?? BaselineMode.OFF;
    _idOf = options.idOf ?? null;
    _viewOf = options.viewOf ?? null;
    _maxFrames = options.maxFrames ?? 1200;
}

/** Return to the default state: OFF, no data, no resolvers. */
export function resetBaseline (): void {
    _mode = BaselineMode.OFF;
    _idOf = null;
    _viewOf = null;
    _maxFrames = 1200;
    _frame = -1;
    _timers.fill(0);
    _counters.fill(0);
    _queries = [];
    _merges = [];
    _requestedBy.clear();
    _frames.length = 0;
}

export function isBaselineEnabled (): boolean {
    return _mode !== BaselineMode.OFF;
}

export function getBaselineMode (): number {
    return _mode;
}

export function beginBaselineFrame (frame: number): void {
    if (_mode === BaselineMode.OFF) { return; }
    _frame = frame;
    _timers.fill(0);
    _counters.fill(0);
    _queries.length = 0;
    _merges.length = 0;
    _requestedBy.clear();
}

export function endBaselineFrame (): void {
    if (_mode === BaselineMode.OFF) { return; }
    const sample: BaselineFrameSample = {
        frame: _frame,
        timers: Array.from(_timers),
        counters: Array.from(_counters),
        queries: (_mode & BaselineMode.CORRECTNESS) !== 0 ? _queries.slice() : [],
        merges: (_mode & BaselineMode.CORRECTNESS) !== 0 ? _merges.slice() : [],
    };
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
    return (_mode & BaselineMode.PERFORMANCE) !== 0 ? _now() : 0;
}

export function baselineTimeEnd (slot: BaselineTimer, start: number): void {
    if (start > 0) {
        _timers[slot] += _now() - start;
    }
}

export function baselineCount (counter: BaselineCounter, n = 1): void {
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        _counters[counter] += n;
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
    const info: BaselineQueryKey = {
        camera: sceneData?.camera ?? null,
        light: sceneData?.light?.light ?? null,
        lightLevel: sceneData?.light?.level ?? 0,
        castShadow: !!k?.castShadows,
        probe: sceneData?.light?.probe ?? null,
    };
    const view = _viewOf ? _viewOf(info) : 'unknown';
    const visibleIds = visible.map((m) => (_idOf ? _idOf(m) : String(m)));
    _queries.push({
        view,
        query: 'camera-frustum',
        requestedBy: _requestedBy.get(resultId) ?? 0,
        candidates,
        visible: visibleIds,
    });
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

/** Bytes handed to the instance vertex buffer upload (called from InstancedBuffer.uploadBuffers). */
export function baselineRecordUpload (bytes: number): void {
    if ((_mode & BaselineMode.PERFORMANCE) !== 0) {
        _counters[BaselineCounter.InstancedValidBytes] += bytes;
        _counters[BaselineCounter.InstancedUploadedBytes] += bytes;
    }
}

/** Snapshot of query/queue counts taken at the end of SceneCulling.buildRenderQueues. */
export function baselineAfterCulling (culling: unknown): void {
    if ((_mode & BaselineMode.PERFORMANCE) === 0) { return; }
    const c = culling as any;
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

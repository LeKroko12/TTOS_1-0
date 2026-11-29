// TTOS 1.0 - TypeScript stripper test corpus (spec rev 5 section 7.10.6)
import type { Shape } from "./shapes.ts";
import { type Shape as S2, area } from "./shapes.ts";

// 3. interface and type aliases (single-line, multi-line, conditional, keyof typeof)
interface Named {
    name: string;
}

export interface BoxLike<T> extends Named {
    value: T;
    tag?: string;
}

type Id<T> = T;
type Result<T> =
    | { ok: true; value: T }
    | { ok: false; error: string }

type Unwrap<T> = T extends Array<infer U> ? U : T;
const sampleObj = { a: 1, b: "two" } as const;
type SampleKey = keyof typeof sampleObj;
type Mapper = (a: number) => string;

// 4. declare statements (including declare enum & declare namespace)
declare const ENV_VER: number;
declare function extLog(msg: string): void;
declare class ExternalWidget<T> {
    draw(): void;
}
declare enum ExtMode {
    Fast,
    Safe,
}
declare namespace ExtNs {
    const flag: boolean;
}
declare module "ambient-mod" {
    export const id: number;
}

// 1 & 2. variable annotations, destructuring, definite assignment
let count: number = 0;
let late!: string;
const pair: [number, string] = [1, "x"];
const { w, h }: Shape = { w: 2, h: 3 };
let [first, second]: [number, string] = pair;
var legacy: boolean | null = null;
const mapper: Mapper = (n: number): string => String(n);

// 6 & 11. function overloads and generics
function fmt(x: number): string;
function fmt(x: string): string;
function fmt(x: number | string): string {
    return String(x);
}

export function id<T>(x: T): T;
export function id<T>(x: T): T {
    return x;
}

// 1, 2, 12, 13. optional/default/rest params, this-param, type predicates & assertions
function sum(a: number, b?: number, c: number = 1, ...rest: number[]): number {
    return a + (b ?? 0) + c + rest.length;
}

function readTag(this: BoxLike<number>, fallback: string): string {
    return this.tag ?? fallback;
}

function isString(v: unknown): v is string {
    return typeof v === "string";
}

function assertDefined(v: unknown): asserts v {
    if (v === undefined) throw new Error("undef");
}

function assertNum(v: unknown): asserts v is number {
    if (typeof v !== "number") throw new Error("nan");
}

// 6. generic arrow functions
const arrowGen1 = <T,>(x: T): T => x;
const arrowGen2 = <T>(x: T) => x;

// 10. classes: abstract, modifiers, implements, index sig, fields, overloads
abstract class Base<T> {
    public readonly id: number = 1;
    protected label?: string;
    y!: number;
    static total: number = 0;
    declare ambientField: string;
    [key: string]: unknown;
    abstract compute(x: T): T;
}

class Box<T> extends Base<T> implements BoxLike<T>, Named {
    public name: string;
    private value: T;

    constructor(name: string, v: T) {
        super();
        this.name = name;
        this.value = v;
    }

    override compute(x: T): T {
        return x;
    }

    pick(i: number): T;
    pick(i: string): T;
    pick(i: number | string): T {
        void i;
        return this.value;
    }

    get current(): T {
        return this.value;
    }
}

// 7, 8, 9. type arguments, as / as const / satisfies, non-null assertions
const n1: number = id<number>(5);
const m = new Map<string, number>();
const b0 = new Box<number>("b", 10);
const b1 = new Box<number>;
const holder = { pick<U>(v: U): U { return v; } };
const picked = holder.pick<string>("ok");
const asNum = (n1 as unknown as number) + 1;
const cfg = { host: "local", port: 80 } satisfies Record<string, string | number>;
const optObj: { nested?: { val: number } } = { nested: { val: 7 } };
const nn1 = optObj.nested!.val;
const arr: number[] = [10, 20];
const nn2 = arr[0]!;

// catch annotation
try {
    assertDefined(nn1);
    assertNum(nn2);
} catch (e: unknown) {
    void e;
}

// JS disambiguations that must remain byte-for-byte intact
const flag: boolean = true;
const tern1 = flag ? n1 : asNum;
const tern2 = flag ? (n1) : (asNum);
const objLit = { a: 1, b: { c: 2 }, f(k: number): number { return k * 2; } };
let sw = 0;
switch (n1) {
    case 1:
        sw = 1;
        break;
    case (5):
        sw = 5;
        break;
    default:
        sw = -1;
        break;
}
outer: for (let i: number = 0; i < 3; i++) {
    if (i === 1) continue outer;
    sw += i;
}
const re = /a:b<c>/g;
const tmpl = `${flag ? "x: y" : "z"}-${(asNum as number) + 1}`;
const cmp = n1 < asNum && sw > 0;
const neq = n1 !== asNum && sw != 0;

// 5. export type & inline type export
export type { BoxLike };
export type * from "./shapes.ts";
export { type Mapper, fmt, sum, readTag, isString, area, arrowGen1, arrowGen2, m, b0, b1, picked, cfg, tern1, tern2, objLit, re, tmpl, cmp, neq, count, late, w, h, first, second, legacy, mapper };

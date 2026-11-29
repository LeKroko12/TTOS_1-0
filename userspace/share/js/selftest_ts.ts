// TTOS 1.0 QuickJS TypeScript automated self-test (/share/js/selftest_ts.ts)
import * as tt_ui from "tt_ui";
import type { Shape } from "./lib/shapes.ts";
import { type Shape as S2, area } from "./lib/shapes.ts";

function assert(cond: boolean, msg?: string): void {
    if (!cond) {
        throw new Error(msg || "assertion failed");
    }
}

// Declarations for test 7 (top-level declare and overloads)
declare const X: number;
declare function f(): void;

function combine(a: number, b: number): number;
function combine(a: string, b: string): string;
function combine(a: number | string, b: number | string): number | string {
    if (typeof a === "number" && typeof b === "number") {
        return a + b;
    }
    return String(a) + String(b);
}

function getLabel(this: { label: string }, prefix: string): string {
    return prefix + this.label;
}

// Top-level interfaces and type aliases for test 2
export interface LocalItem {
    id: number;
    name: string;
}

type Mode =
    | "alpha"
    | "beta";

type Unwrap<T> = T extends Array<infer U> ? U : T;

function check_1_annotations(): void {
    const a: number = 10;
    let b: string = "hi";
    assert(a === 10 && b === "hi");

    function greet(name: string, title?: string, count: number = 1): string {
        return `${title ? title + " " : ""}${name}x${count}`;
    }
    assert(greet("TTOS") === "TTOSx1");
    assert(greet("TTOS", "Dr", 2) === "Dr TTOSx2");

    function sumAll(...xs: number[]): number {
        let total: number = 0;
        for (const v of xs) {
            total += v;
        }
        return total;
    }
    assert(sumAll(1, 2, 3, 4) === 10);

    let caught: boolean = false;
    try {
        throw new Error("typed_catch");
    } catch (e: unknown) {
        caught = e instanceof Error && e.message === "typed_catch";
    }
    assert(caught);
}

function check_2_types(): void {
    const item: LocalItem = { id: 1, name: "one" };
    const mode: Mode = "alpha";
    const obj: { k: string; v: number } = { k: "a", v: 7 };
    const tup: [string, number] = ["ok", 42];
    const fn: (a: number) => string = (a: number): string => String(a * 2);
    const unwrapped: Unwrap<number[]> = 99;

    const palette = { bg: 1, fg: 2 };
    type PalKey = keyof typeof palette;
    const pk: PalKey = "bg";

    assert(item.id === 1 && mode === "alpha");
    assert(obj.v === 7 && tup[1] === 42);
    assert(fn(21) === "42" && unwrapped === 99);
    assert(palette[pk] === 1);
}

function check_3_generics(): void {
    function id<T>(x: T): T {
        return x;
    }
    assert(id<number>(5) === 5);

    const m = new Map<string, number>();
    m.set("k", 123);
    assert(m.get("k") === 123);

    const arrow = <T,>(x: T): T => x;
    assert(arrow<string>("ts") === "ts");

    class Box<T> {
        private value: T;
        constructor(v: T) {
            this.value = v;
        }
        get(): T {
            return this.value;
        }
    }
    const box = new Box<number>(88);
    assert(box.get() === 88);
}

function check_4_classes(): void {
    interface Printable {
        describe(): string;
    }
    interface Dict {
        [key: string]: number;
    }
    const d: Dict = { x: 3 };
    assert(d["x"] === 3);

    class Bag {
        [key: string]: number;
        x: number = 3;
    }
    const bag = new Bag();
    assert(bag.x === 3);

    abstract class AbstractCounter implements Printable {
        public readonly tag: string;
        protected count: number;
        private secret: number;
        public static kind: string = "Counter";
        public opt?: number;
        public def!: number;

        constructor(tag: string, start: number) {
            this.tag = tag;
            this.count = start;
            this.secret = start + 1;
            this.def = 10;
        }

        abstract step(): number;

        describe(): string {
            return `${this.tag}:${this.count}:${this.secret}:${this.def}`;
        }
    }

    class ConcreteCounter extends AbstractCounter {
        constructor(tag: string) {
            super(tag, 5);
        }

        override step(): number {
            this.count += 1;
            return this.count;
        }

        add(n: number): number;
        add(n: string): string;
        add(n: number | string): number | string {
            if (typeof n === "number") {
                return this.count + n;
            }
            return this.tag + n;
        }
    }

    const c = new ConcreteCounter("c");
    assert(c.step() === 6);
    assert(c.describe() === "c:6:6:10");
    assert(c.add(4) === 10);
    assert(c.add("!") === "c!");
    assert(AbstractCounter.kind === "Counter");
}

function check_5_assertions(): void {
    const raw: unknown = "hello";
    const s = (raw as unknown) as string;
    assert(s === "hello");

    const tuple = [1, 2] as const;
    assert(tuple[0] === 1 && tuple[1] === 2);

    const cfg = { port: 80 } satisfies { port: number };
    assert(cfg.port === 80);

    const rec: { y: number } | null = { y: 7 };
    assert(rec!.y === 7);

    const arr: (number | null)[] = [9];
    assert(arr[0]! === 9);

    const a: number = 1;
    const b: number = 2;
    const c: number = 4;
    const d: number = 3;
    assert(a < b && c > d);
}

function check_6_imports(): void {
    const s1: Shape = { w: 2, h: 3 };
    const s2: S2 = s1;
    assert(area(s2) === 6);
}

function check_7_declare(): void {
    assert(typeof X === "undefined");
    assert(typeof f === "undefined");
    assert(combine(2, 3) === 5);
    assert(combine("a", "b") === "ab");
    const holder = { label: "TTOS", getLabel };
    assert(holder.getLabel("hi:") === "hi:TTOS");
}

function check_8_js_intact(): void {
    const cond: boolean = true;
    const tv: number = cond ? 10 : 20;
    assert(tv === 10);

    const lit = { a: 1, b: { c: 2 } };
    assert(lit.b.c === 2);

    let sw: number = 0;
    switch (1) {
        case 1:
            sw = 42;
            break;
        default:
            sw = -1;
            break;
    }
    assert(sw === 42);

    let sum: number = 0;
    outer: for (let i = 0; i < 3; ++i) {
        for (let j = 0; j < 3; ++j) {
            if (j === 1) break outer;
            sum += 1;
        }
    }
    assert(sum === 1);

    assert(/a:b/.test("a:b") === true);
    const t: boolean = true;
    assert(`${t ? "x: y" : "z"}` === "x: y");
}

function throw_at_fixed_line(): never {
    throw new Error("p");
}

const FIXED_THROW_LINE: number = 254;

function check_9_positions(): void {
    let stackStr: string = "";
    try {
        throw_at_fixed_line();
    } catch (e: unknown) {
        if (e instanceof Error && typeof e.stack === "string") {
            stackStr = e.stack;
        }
    }
    const marker: string = `selftest_ts.ts:${FIXED_THROW_LINE}`;
    assert(stackStr.includes(marker), `expected ${marker} in ${stackStr}`);
}

function check_10_tt_ui(): void {
    const w: tt_ui.Window = new tt_ui.Window("ts", 200, 120);
    w.add_button("ok", 10, 10, (): void => {});
    assert(tt_ui.pump(0) >= 0);
    w.close();
}

const TESTS: Array<[number, string, () => void | string]> = [
    [1, "annotations", check_1_annotations],
    [2, "types", check_2_types],
    [3, "generics", check_3_generics],
    [4, "classes", check_4_classes],
    [5, "assertions", check_5_assertions],
    [6, "imports", check_6_imports],
    [7, "declare", check_7_declare],
    [8, "js_intact", check_8_js_intact],
    [9, "positions", check_9_positions],
    [10, "tt_ui", check_10_tt_ui],
];

for (const [num, name, fn] of TESTS) {
    try {
        const res = fn();
        const status = res === "skip" ? "skip" : "ok";
        console.log(`[ts] ${num} ${name} ${status}`);
    } catch (err: unknown) {
        console.error(`[ts] ${num} ${name} FAIL:`, err);
        console.log(`TS_SELFTEST FAIL ${num}`);
        ttos.exit(num);
    }
}

console.log("TS_SELFTEST OK");
ttos.exit(0);

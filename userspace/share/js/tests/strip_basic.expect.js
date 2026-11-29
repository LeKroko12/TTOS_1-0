// TTOS 1.0 - TypeScript stripper test corpus (spec rev 5 section 7.10.6)
import { area } from "./shapes.ts";

// 3. interface and type aliases (single-line, multi-line, conditional, keyof typeof)
const sampleObj = { a: 1, b: "two" };

// 4. declare statements (including declare enum & declare namespace)

// 1 & 2. variable annotations, destructuring, definite assignment
let count = 0;
let late;
const pair = [1, "x"];
const { w, h } = { w: 2, h: 3 };
let [first, second] = pair;
var legacy = null;
const mapper = (n) => String(n);

// 6 & 11. function overloads and generics
function fmt(x) {
    return String(x);
}

export function id(x) {
    return x;
}

// 1, 2, 12, 13. optional/default/rest params, this-param, type predicates & assertions
function sum(a, b, c = 1, ...rest) {
    return a + (b ?? 0) + c + rest.length;
}

function readTag(fallback) {
    return this.tag ?? fallback;
}

function isString(v) {
    return typeof v === "string";
}

function assertDefined(v) {
    if (v === undefined) throw new Error("undef");
}

function assertNum(v) {
    if (typeof v !== "number") throw new Error("nan");
}

// 6. generic arrow functions
const arrowGen1 = (x) => x;
const arrowGen2 = (x) => x;

// 10. classes: abstract, modifiers, implements, index sig, fields, overloads
class Base {
    id = 1;
    label;
    y;
    static total = 0;
}

class Box extends Base {
    name;
    value;

    constructor(name, v) {
        super();
        this.name = name;
        this.value = v;
    }

    compute(x) {
        return x;
    }

    pick(i) {
        void i;
        return this.value;
    }

    get current() {
        return this.value;
    }
}

// 7, 8, 9. type arguments, as / as const / satisfies, non-null assertions
const n1 = id(5);
const m = new Map();
const b0 = new Box("b", 10);
const b1 = new Box;
const holder = { pick(v) { return v; } };
const picked = holder.pick("ok");
const asNum = (n1) + 1;
const cfg = { host: "local", port: 80 };
const optObj = { nested: { val: 7 } };
const nn1 = optObj.nested.val;
const arr = [10, 20];
const nn2 = arr[0];

// catch annotation
try {
    assertDefined(nn1);
    assertNum(nn2);
} catch (e) {
    void e;
}

// JS disambiguations that must remain byte-for-byte intact
const flag = true;
const tern1 = flag ? n1 : asNum;
const tern2 = flag ? (n1) : (asNum);
const objLit = { a: 1, b: { c: 2 }, f(k) { return k * 2; } };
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
outer: for (let i = 0; i < 3; i++) {
    if (i === 1) continue outer;
    sw += i;
}
const re = /a:b<c>/g;
const tmpl = `${flag ? "x: y" : "z"}-${(asNum) + 1}`;
const cmp = n1 < asNum && sw > 0;
const neq = n1 !== asNum && sw != 0;

// 5. export type & inline type export
export { fmt, sum, readTag, isString, area, arrowGen1, arrowGen2, m, b0, b1, picked, cfg, tern1, tern2, objLit, re, tmpl, cmp, neq, count, late, w, h, first, second, legacy, mapper };

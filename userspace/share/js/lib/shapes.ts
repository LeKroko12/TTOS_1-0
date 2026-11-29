// TypeScript geometry module (/share/js/lib/shapes.ts)

export interface Shape {
    w: number;
    h: number;
}

export function area(s: Shape): number {
    return s.w * s.h;
}

// TTOS 1.0 - Unsupported TypeScript construct test: parameter property (spec section 7.10.6)
class Account {
    constructor(private username: string) {}
}
const acc = new Account("ttos");
console.log(acc);

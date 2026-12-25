// SPDX-License-Identifier: MPL-2.0
const Sha = @import("std").crypto.hash.sha2.Sha256;
var ctx: Sha = undefined;
export fn sha_start() void { ctx = Sha.init(.{}); }
export fn sha_feed(p: [*]const u8, n: usize) void { ctx.update(p[0..n]); }
export fn sha_finish(out: *[32]u8) void { ctx.final(out); }

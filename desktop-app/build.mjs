import { copyFile, mkdir, readFile, writeFile } from "node:fs/promises";
import { resolve } from "node:path";

const root = resolve(import.meta.dirname);
const output = resolve(root, "dist");
const source = resolve(root, "src");
const html = await readFile(resolve(root, "index.html"), "utf8");
const javascript = await readFile(resolve(source, "main.js"), "utf8");
const memoryModule = await readFile(resolve(source, "memory.js"), "utf8");
const css = await readFile(resolve(source, "style.css"), "utf8");

if (javascript.includes("@tauri-apps/") || javascript.includes('from "vite"')) {
  throw new Error("前端生产入口包含未安装的外部模块");
}
if (memoryModule.includes("@tauri-apps/") || memoryModule.includes('from "vite"')) {
  throw new Error("对弈记忆模块包含未安装的外部模块");
}

await mkdir(output, { recursive: true });
await writeFile(
  resolve(output, "index.html"),
  html
    .replace('<link rel="stylesheet" href="/src/style.css" />', '<link rel="stylesheet" href="/style.css" />')
    .replace('<script type="module" src="/src/main.js"></script>', '<script type="module" src="/main.js"></script>'),
  "utf8",
);
await copyFile(resolve(source, "main.js"), resolve(output, "main.js"));
for (const name of ["memory.js", "controls.js", "scene-bank.js", "match-scenes.js", "pet-events.js"]) {
  await copyFile(resolve(source, name), resolve(output, name));
}
await copyFile(resolve(source, "style.css"), resolve(output, "style.css"));
for (const sprite of ["whale_idle.png", "whale_think.png", "whale_smug.png", "whale_panic.png", "whale_dizzy.png", "whale_peek.png"]) {
  await copyFile(resolve(source, sprite), resolve(output, sprite));
}
console.log("Production frontend written to dist/ (game and dialogue modules, style.css, index.html, 6 whale sprites)");

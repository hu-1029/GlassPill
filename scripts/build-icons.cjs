// 仅更换品牌素材时运行。常规构建直接使用仓库内的 ICO。
const fs = require('node:fs/promises');
const path = require('node:path');
const sharp = require('sharp');

const root = path.resolve(__dirname, '..');
const sizes = [16, 20, 24, 28, 32, 40, 48, 64, 96, 128, 256];

async function buildIcon(source, output) {
    // 两份原稿左侧 256 × 256 区域均为图标。横版仅取图形，排除字标。
    const svg = await fs.readFile(path.join(root, 'logo', source), 'utf8');
    const symbol = svg.replace(/<text\b[^>]*>[\s\S]*?<\/text>/g, '');
    const master = await sharp(Buffer.from(symbol), { density: 288 })
        .extract({ left: 0, top: 0, width: 1024, height: 1024 })
        .png().toBuffer();

    // ICONDIR 后紧跟各分辨率的 ICONDIRENTRY 和带透明通道的 PNG。
    const header = Buffer.alloc(6 + 16 * sizes.length);
    header.writeUInt16LE(1, 2);
    header.writeUInt16LE(sizes.length, 4);
    const chunks = [header];
    let offset = header.length;
    for (const [index, size] of sizes.entries()) {
        const png = await sharp(master).resize(size, size).png().toBuffer();
        const entry = 6 + 16 * index;
        header[entry] = header[entry + 1] = size === 256 ? 0 : size;
        header.writeUInt16LE(1, entry + 4);
        header.writeUInt16LE(32, entry + 6);
        header.writeUInt32LE(png.length, entry + 8);
        header.writeUInt32LE(offset, entry + 12);
        chunks.push(png);
        offset += png.length;
    }
    await fs.writeFile(path.join(root, 'resources', 'icons', output), Buffer.concat(chunks));
}

Promise.all([
    buildIcon('glasspill.svg', 'tray_light.ico'),
    buildIcon('glasspill-horizontal.svg', 'tray_dark.ico'),
]).catch(error => {
    console.error(error);
    process.exitCode = 1;
});

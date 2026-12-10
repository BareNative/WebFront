// The amount of drawing of the Game of Life board, without a framework: 32 x 32 isometric cells.
const context = document.querySelector('canvas').getContext('2d');
for (let y = 0; y < 32; y++)
    for (let x = 0; x < 32; x++) {
        const px = 480 + (x - y) * 13, py = 115 + (x + y) * 7;
        context.beginPath();
        context.moveTo(px, py); context.lineTo(px + 12, py + 6); context.lineTo(px, py + 12); context.lineTo(px - 12, py + 6);
        context.closePath();
        context.fillStyle = 'rgba(145,190,182,.075)'; context.fill();
        context.strokeStyle = 'rgba(160,207,195,.12)'; context.stroke();
    }

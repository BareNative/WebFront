// The page of the scene test: it says hello at each load and tells each touch of its block, which it receives over the scene.
await webFront.ready;
document.getElementById('block').addEventListener('pointerup', () => webFront.cppFunction('touched')());
await webFront.cppFunction('hello')();

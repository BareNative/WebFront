// The page of a second scene: its own connection, its own UI.
await webFront.ready;
const twice = await webFront.cppFunction('twice')(7);
window.cppSaid = text => webFront.cppFunction('sceneTwo')(`${twice}:${text}`);
await webFront.cppFunction('pokeMe')();

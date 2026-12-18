await webFront.ready;
const answer = await webFront.cppFunction('twice')(21);
await webFront.cppFunction('report')(`consumer=${answer}`);

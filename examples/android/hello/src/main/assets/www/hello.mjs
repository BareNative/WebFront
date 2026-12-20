await webFront.ready;
const answer = await webFront.cppFunction('twice')(21);
document.getElementById('answer').textContent = `The application says 2 × 21 = ${answer}`;
await webFront.cppFunction('report')(`consumer=${answer}`);

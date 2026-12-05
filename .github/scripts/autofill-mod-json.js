// Fills in mod.json "id" and "developer" from the GitHub account that owns the repo,
// so nobody has to hand-edit mod.json before building. Runs inside the CI workflow.
const fs = require('fs');

const owner = process.env.OWNER || '';
if (!owner) {
	console.log('OWNER not set; leaving mod.json as is.');
	process.exit(0);
}

// Geode mod ids are lowercase [a-z0-9_-.] in the form "developer.modname"
const dev = owner.toLowerCase().replace(/[^a-z0-9_-]/g, '-');
const mod = JSON.parse(fs.readFileSync('mod.json', 'utf8'));
mod.id = `${dev}.ai-decorator`;
mod.developer = owner;
fs.writeFileSync('mod.json', JSON.stringify(mod, null, '\t') + '\n');
console.log(`mod.json -> id=${mod.id}, developer=${mod.developer}`);

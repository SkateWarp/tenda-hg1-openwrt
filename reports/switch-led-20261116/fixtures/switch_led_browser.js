/* Drive the standard LuCI LED form with the VM's labeled sysfs fixture. */
'use strict';
const fs = require('fs');
const { chromium } = require(process.env.HG1_PLAYWRIGHT_MODULE);

(async () => {
	const report = { status: 'RUNNING', checks: [], scope: 'Actual installed LuCI and UCI, with synthetic LED class files in Malta.' };
	let browser;
	try {
		browser = await chromium.launch({ executablePath: process.env.HG1_BROWSER, headless: true,
			args: ['--no-sandbox', '--disable-dev-shm-usage'] });
		const context = await browser.newContext({ ignoreHTTPSErrors: true });
		const page = await context.newPage();
		const route = process.env.HG1_LUCI_URL + '/cgi-bin/luci/admin/system/leds';
		page.setDefaultTimeout(90000);
		const check = (name, pass) => {
			report.checks.push({ name, pass });
			if (!pass) throw new Error(name);
		};
		await page.goto(route, { waitUntil: 'domcontentloaded', timeout: 120000 });
		const user = page.locator('input[name="luci_username"]');
		if (await user.count()) {
			await user.fill('root');
			await page.getByRole('button', { name: 'Log in', exact: true }).click();
		}
		await page.getByRole('button', { name: 'Add LED action', exact: true }).waitFor();

		const inventory = await page.evaluate(async () => {
			const rpc = await L.require('rpc');
			return rpc.declare({object: 'luci', method: 'getLEDs', expect: {'': {}}})();
		});
		check('Real LED RPC finds both fixture devices', !!inventory.lan && !!inventory['green:power']);
		check('Only the LAN device advertises the switch trigger', inventory.lan.triggers.includes('switch-link') &&
			!inventory['green:power'].triggers.includes('switch-link'));

		async function add(name, device, trigger) {
			await page.getByRole('button', { name: 'Add LED action', exact: true }).click();
			const modal = page.locator('.modal');
			await modal.getByRole('textbox', {name: 'Name', exact: true}).fill(name);
			await modal.locator('select[id$=".sysfs"]').selectOption(device);
			await modal.locator('select[id$=".trigger"]').selectOption(trigger);
			await modal.getByRole('button', { name: 'Save', exact: true }).click();
			await modal.waitFor({ state: 'hidden' });
		}
		await add('LAN activity', 'lan', 'switch-link');
		await add('Power', 'green:power', 'default-on');
		await Promise.all([
			page.waitForNavigation({ waitUntil: 'domcontentloaded', timeout: 240000 }),
			page.locator('.cbi-button-apply').click(),
		]);
		await page.getByRole('button', { name: 'Add LED action', exact: true }).waitFor();
		const settings = await page.evaluate(async () => {
			const uci = await L.require('uci');
			await uci.load('system');
			return uci.sections('system', 'led');
		});
		check('Standard form saves LAN automatic switch mode', settings.some(x => x.sysfs === 'lan' && x.trigger === 'switch-link'));
		check('Standard form saves the power LED trigger', settings.some(x => x.sysfs === 'green:power' && x.trigger === 'default-on'));
		report.status = 'PASS';
	} catch (error) {
		report.status = 'FAIL';
		report.error = String(error);
		process.exitCode = 1;
	} finally {
		fs.writeFileSync(process.env.HG1_LED_REPORT, JSON.stringify(report, null, 2) + '\n');
		if (browser) await browser.close();
	}
})().catch(error => { console.error(error); process.exitCode = 1; });

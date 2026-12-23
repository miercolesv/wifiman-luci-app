// Opens the LuCI page in a browser, switches the service off and on, and prints
// what the page shows each time. The router must have no root password.
//   node luci-page.js <router URL> <screenshot.png>      needs playwright
const { chromium } = require('playwright');
const [, , router, picture] = process.argv;
const luci = router + '/cgi-bin/luci/';

(async () => {
	const browser = await chromium.launch();
	const page = await browser.newPage({ viewport: { width: 1100, height: 1000 }, deviceScaleFactor: 2 });
	const status = async () => (await page.locator('#view').innerText()).split('\n')
		.filter(line => /^(Service|Open|Speed|Since)/.test(line)).join(' | ');
	const expect = async (what, pattern) => {
		for (let i = 0; i < 25; i++) {
			if (pattern.test(await status().catch(() => '')))
				return console.log('ok      ' + what + ': ' + await status());
			await page.waitForTimeout(1000);
		}
		throw new Error(what + ': ' + await status());
	};
	const toggle = async () => {
		await page.goto(luci + 'admin/services/wifiman-speedtest');
		await page.waitForSelector('text=Open connections');
		await page.locator('#view input[type=checkbox]').first().click({ force: true });
		await page.locator('.cbi-page-actions .cbi-button-apply').first().click();
	};

	await page.goto(luci);
	await page.fill('input[name=luci_username]', 'root');
	await page.click('.btn.cbi-button-positive, button[type=submit], input[type=submit]');
	await page.waitForSelector('text=Log out');
	page.on('pageerror', error => { throw error; });
	await page.goto(luci + 'admin/services/wifiman-speedtest');
	await expect('shown', /Service\s+Running.*Open connections\s+\d/);
	await page.screenshot({ path: picture });
	await toggle();
	await expect('switched off', /Not running/);
	await toggle();
	await expect('switched on', /Service\s+Running.*Open connections\s+\d/);
	await browser.close();
})().catch(error => { console.log('FAILED  ' + error.message); process.exit(1); });

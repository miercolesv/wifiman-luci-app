// Opens the LuCI page in a browser, switches the service off and on, and prints
// what the page shows each time. Then it switches the DNS check of the app on and
// off and asks the router for a name each time. The router must have no root
// password and find *.wifiman.ubncloud.com (dns-rebind-test.sh has a stand-in).
//   node luci-page.js <router URL> <screenshot.png> <ssh command for the router>
// needs playwright
const { chromium } = require('playwright');
const { execSync } = require('child_process');
const [, , router, picture, ssh] = process.argv;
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
	const open = async () => {
		await page.goto(luci + 'admin/services/wifiman-speedtest');
		await page.waitForSelector('text=Open connections');
	};
	const box = name => page.locator(`#view [data-name=${name}] input[type=checkbox]`);
	const toggle = async name => {
		await open();
		await box(name).click({ force: true });
		await page.locator('.cbi-page-actions .cbi-button-apply').first().click();
	};
	const dnsCheck = async wanted => {
		for (let i = 0; i < 20; i++) {
			await page.waitForTimeout(3000);
			await open();
			if (await box('dns_check').isChecked() == wanted)
				return console.log('ok      DNS check ' + (wanted ? 'on' : 'off') + ' after opening the page again');
		}
		throw new Error('DNS check is not ' + (wanted ? 'on' : 'off'));
	};
	const lookup = async wanted => {
		for (let i = 0; i < 15; i++) {
			const answer = execSync(`${ssh} 'nslookup wmA${Date.now()}.wifiman.ubncloud.com 127.0.0.1 2>&1; true'`).toString();
			if (!/refused|timed out/.test(answer) && /192\.0\.2\.0/.test(answer) == wanted)
				return console.log('ok      the router ' + (wanted ? 'passes on' : 'drops') + ' the answer');
			await page.waitForTimeout(2000);
		}
		throw new Error('the router ' + (wanted ? 'drops' : 'passes on') + ' the answer');
	};

	await page.goto(luci);
	await page.fill('input[name=luci_username]', 'root');
	await page.click('.btn.cbi-button-positive, button[type=submit], input[type=submit]');
	await page.waitForSelector('text=Log out');
	page.on('pageerror', error => { throw error; });
	await page.goto(luci + 'admin/services/wifiman-speedtest');
	await expect('shown', /Service\s+Running.*Open connections\s+\d/);
	await page.screenshot({ path: picture });
	await toggle('enabled');
	await expect('switched off', /Not running/);
	await toggle('enabled');
	await expect('switched on', /Service\s+Running.*Open connections\s+\d/);
	await dnsCheck(false);
	await lookup(false);
	await toggle('dns_check');
	await dnsCheck(true);
	await lookup(true);
	await toggle('dns_check');
	await dnsCheck(false);
	await lookup(false);
	await browser.close();
})().catch(error => { console.log('FAILED  ' + error.message); process.exit(1); });

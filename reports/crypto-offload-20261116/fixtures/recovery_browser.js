'use strict';
const fs = require('fs');
const path = require('path');
const {chromium} = require(process.env.HG1_PLAYWRIGHT_MODULE);

(async () => {
    const output = process.env.HG1_LUCI_OUTPUT;
    const report = {status: 'RUNNING', checks: [], javascript_errors: [],
        scope: 'Exact target LuCI on the substitute Malta kernel. Real authenticated RPC refusal and UCI persistence; explicitly synthetic recovery states/actions for UI checks. No GPON hardware emulation.'};
    const browser = await chromium.launch({executablePath: process.env.HG1_BROWSER,
        headless: true, args: ['--no-sandbox', '--disable-dev-shm-usage']});
    const context = await browser.newContext({ignoreHTTPSErrors: true, viewport: {width: 1366, height: 1000}});
    const page = await context.newPage();
    page.setDefaultTimeout(60000);
    page.on('pageerror', error => report.javascript_errors.push(String(error)));
    const base = process.env.HG1_LUCI_URL;
    const url = base + '/cgi-bin/luci/admin/gpon/optics';
    const check = (name, pass, detail = {}) => {
        report.checks.push({name, pass: !!pass, ...detail});
        if (!pass) throw new Error(name);
    };
    let mode = 'fault', calls = 0, delayRecover = false;
    const endpoint = /\/ubus(?:[/?]|$)/;
    async function open() {
        await page.goto(url, {waitUntil: 'domcontentloaded', timeout: 120000});
        await page.locator('#cbi-gpon').waitFor();
        await page.waitForFunction(() => !document.querySelector('#view .spinning'));
    }
    try {
        await page.goto(url, {waitUntil: 'domcontentloaded', timeout: 120000});
        await page.locator('input[name="luci_username"]').fill('root');
        await page.locator('input[name="luci_password"]').fill('');
        await page.getByRole('button', {name: 'Log in', exact: true}).click();
        await page.locator('#cbi-gpon').waitFor();
        const sid = await page.evaluate(() => L.env.sessionid);
        const rpc = async (session, method) => (await (await page.request.post(base + '/ubus', {
            data: {jsonrpc: '2.0', id: 1, method: 'call', params: [session, 'hg1', method, {}]}
        })).json());
        const actual = await rpc(sid, 'optical_recover');
        check('Installed authenticated optical recovery RPC loads and refuses unsupported Malta board',
            actual.result?.[0] === 0 && actual.result?.[1]?.ok === false);
        const denied = await rpc('0'.repeat(32), 'optical_recover');
        check('Unauthenticated optical recovery is denied', denied.error?.code === -32002 || denied.result?.[0] === 6);
        check('Unavailable kernel capability hides the recovery action', await page.getByRole('button', {name: 'Recover optics', exact: true}).count() === 0);
        await page.getByText('Recovery is not available with the running firmware.', {exact: true}).waitFor();
        check('Unavailable kernel capability explains the disabled policy', true);

        await page.route(endpoint, async route => {
            const data = route.request().postDataJSON();
            const requests = Array.isArray(data) ? data : [data];
            const relevant = requests.filter(r => r?.method === 'call' && r.params?.[1] === 'hg1' && ['status', 'optical_recover'].includes(r.params?.[2]));
            if (!relevant.length) return route.continue();
            const response = await route.fetch();
            const body = await response.json();
            for (const answer of Array.isArray(body) ? body : [body]) {
                const request = relevant.find(r => r.id === answer.id);
                if (!request || answer.result?.[0] !== 0) continue;
                if (request.params[2] === 'optical_recover') {
                    calls++;
                    if (delayRecover) await new Promise(resolve => setTimeout(resolve, 800));
                    answer.result[1] = mode === 'failure' ? {ok: false, error: 'Synthetic recovery refusal'} : {ok: true};
                } else {
                    const st = answer.result[1];
                    st.health = {...st.health, onu_state: 1, los: 1};
                    st.optical = {};
                    st.optical_pending = mode === 'identity';
                    st.runtime = {schema: 1, running: mode === 'healthy' ? 1 : 0,
                        attempted: 1, error: mode === 'healthy' ? 0 : -5, restart_allowed: 0,
                        valid_channels: 0, recovery: {policy: 'automatic',
                            state: mode === 'shutdown' ? 'blocked' : mode === 'healthy' ? 'recovered' : 'failed',
                            allowed: mode === 'healthy' ? 0 : 1, successes: mode === 'healthy' ? 1 : 0}};
                }
            }
            await route.fulfill({response, json: body});
        });
        await open();
        const button = () => page.getByRole('button', {name: 'Recover optics', exact: true});
        check('Synthetic fault enables explicit recovery', await button().isEnabled());
        await page.getByLabel('Recovery policy', {exact: true}).selectOption('manual');
        await Promise.all([
            page.waitForNavigation({waitUntil: 'domcontentloaded', timeout: 240000}),
            page.locator('.cbi-button-apply').click()
        ]);
        await page.locator('#cbi-gpon').waitFor();
        const config = await (await page.request.post(base + '/ubus', {data: {jsonrpc: '2.0', id: 2,
            method: 'call', params: [sid, 'uci', 'get', {config: 'gpon', section: 'optical'}]}})).json();
        check('Real LuCI Save and Apply commits the manual recovery policy', config.result?.[1]?.values?.recovery === 'manual');
        delayRecover = true;
        await button().click();
        check('Recovery action disables repeat clicks while awaiting RPC', await button().isDisabled());
        await page.getByText('Optical recovery completed. Registration and service setup can now resume.', {exact: true}).waitFor();
        check('Synthetic successful action displays completion', calls === 1);
        mode = 'failure'; delayRecover = false;
        await open(); await button().click();
        await page.getByText('Synthetic recovery refusal', {exact: true}).waitFor();
        check('Synthetic failed action displays refusal', calls === 2);
        mode = 'identity'; await open();
        check('Pending saved identity disables optical recovery', await button().isDisabled());
        await page.getByText('Saved optical changes require a reboot.', {exact: true}).waitFor();
        mode = 'shutdown'; await open();
        await page.getByText('Shutdown retry needed', {exact: true}).waitFor();
        check('Failed shutdown remains actionable with an explicit retry', await button().isEnabled());
        await page.evaluate(() => {
            const note = document.createElement('div'); note.textContent = 'Synthetic recovery state · QEMU userspace';
            note.style.cssText = 'position:fixed;bottom:0;left:0;right:0;background:#71460b;color:white;padding:8px;text-align:center;z-index:99999';
            document.body.appendChild(note);
        });
        await page.screenshot({path: path.join(output, 'synthetic-shutdown-retry.png'), fullPage: true});
        mode = 'healthy'; await open();
        check('Running optics disable recovery and retain unavailable measurements',
            await button().isDisabled() && !(await page.locator('#view').innerText()).includes('0.00 dBm'));
        check('Optical form produces no JavaScript exceptions', report.javascript_errors.length === 0);
        report.synthetic_recovery_actions = calls;
        report.status = 'PASS';
    } catch (error) {
        report.status = 'FAIL'; report.error = String(error);
        await page.screenshot({path: path.join(output, 'failure.png'), fullPage: true}).catch(() => {});
        process.exitCode = 1;
    } finally {
        fs.writeFileSync(path.join(output, 'browser.json'), JSON.stringify(report, null, 2) + '\n');
        await browser.close();
    }
    console.log(JSON.stringify(report, null, 2));
})();

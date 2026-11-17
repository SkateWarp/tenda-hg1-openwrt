/* Exercise the installed LuCI with an actual headless browser, not a mock DOM. */
'use strict';
const fs = require('fs');
const path = require('path');
const { chromium } = require(process.env.HG1_PLAYWRIGHT_MODULE);

(async () => {
    const output = process.env.HG1_LUCI_OUTPUT;
    const report = { status: 'RUNNING', checks: [], javascript_errors: [], expected_validation_errors: [], scope: 'Browser against the exact HG1 rootfs on the substitute QEMU kernel; no optical or ASIC validation' };
    const browser = process.env.HG1_BROWSER_CDP
        ? await chromium.connectOverCDP(process.env.HG1_BROWSER_CDP)
        : await chromium.launch({ executablePath: process.env.HG1_BROWSER,
            headless: true, args: ['--no-sandbox', '--disable-dev-shm-usage'] });
    const context = await browser.newContext({ ignoreHTTPSErrors: true, viewport: { width: 1366, height: 1000 } });
    const page = await context.newPage();
    page.setDefaultTimeout(60000);
    let testingInvalidSerial = false;
    page.on('pageerror', error => {
        const text = String(error);
        if (testingInvalidSerial && text === 'TypeError: Option "GPON serial number" contains an invalid input value. Expected a serial such as TEST01234567.')
            report.expected_validation_errors.push(text);
        else report.javascript_errors.push(text);
    });
    const base = process.env.HG1_LUCI_URL + '/cgi-bin/luci/';
    const check = (name, pass, details = {}) => {
        report.checks.push({ name, pass: !!pass, ...details });
        if (!pass) throw new Error(name);
    };
    try {
        await page.goto(base + 'admin/gpon/vlan', { waitUntil: 'domcontentloaded', timeout: 120000 });
        console.log('Login page received');
        await page.locator('input[name="luci_username"]').fill('root');
        await page.locator('input[name="luci_password"]').fill(process.env.HG1_LUCI_PASSWORD);
        await page.getByRole('button', { name: 'Log in', exact: true }).click();
        await page.waitForSelector('#cbi-hg1');
        check('LuCI permits first-time local setup without an embedded password', true);
        console.log('Setting the root password through LuCI');
        await page.goto(base + 'admin/system/admin/password', {waitUntil: 'domcontentloaded', timeout: 120000});
        const userSelector = page.locator('[id="cbid.json.data.user"]');
        await userSelector.click();
        await userSelector.locator('li[data-value="root"]:visible').first().click();
        await page.getByLabel('Password', {exact: true}).fill(process.env.HG1_LUCI_NEW_PASSWORD);
        await page.getByLabel('Confirmation', {exact: true}).fill(process.env.HG1_LUCI_NEW_PASSWORD);
        await page.getByRole('button', {name: 'Save', exact: true}).click();
        await page.getByText('The system password has been successfully changed.', {exact: true}).waitFor();
        await context.clearCookies();
        await page.goto(base + 'admin/gpon/vlan', {waitUntil: 'domcontentloaded', timeout: 120000});
        await page.locator('input[name="luci_username"]').fill('root');
        await page.locator('input[name="luci_password"]').fill(process.env.HG1_LUCI_NEW_PASSWORD);
        await page.getByRole('button', {name: 'Log in', exact: true}).click();
        await page.waitForSelector('#cbi-hg1');
        check('LuCI sets the root password and accepts a fresh authenticated session', true);
        const pages = [
            ['admin/gpon/overview', 'Connection overview', 'hg1-overview'],
            ['admin/gpon/internet', 'Interfaces', 'interfaces-bookmark'],
            ['admin/gpon/services', 'Routed services', 'hg1-services'],
            ['admin/gpon/optics', 'Identity and optics', 'hg1-optics'],
            ['admin/gpon/vlan', 'VLAN forwarding', 'hg1-vlan'],
            ['admin/network/network', 'Interfaces', 'interfaces'],
            ['admin/network/dhcp', 'DHCP', 'dhcp'],
            ['admin/network/dns', 'DNS', 'dns'],
            ['admin/network/firewall/zones', 'Firewall', 'firewall'],
            ['admin/network/firewall/forwards', 'Port Forwards', 'port-forwards'],
            ['admin/network/firewall/rules', 'Traffic Rules', 'firewall-rules'],
            ['admin/system/system', 'System', 'system'],
            ['admin/system/package-manager', 'Upload Package', 'software'],
            ['admin/system/admin/password', 'Confirmation', 'password'],
            ['admin/system/flash', 'Backup', 'backup-upgrade'],
            ['admin/services/telemetry', 'Telemetry service', 'telemetry'],
            ['admin/gpon/telemetry', 'Telemetry service', 'telemetry-bookmark']
        ];
        for (const [url, text, filename] of pages) {
            console.log('Opening ' + filename);
            await page.goto(base + url, { waitUntil: 'domcontentloaded', timeout: 120000 });
            await page.locator('#view').getByText(text, { exact: false }).first().waitFor({ timeout: 90000 });
            await page.waitForFunction(() => !document.querySelector('#view .spinning'));
            const body = await page.locator('#view').innerText();
            check(filename + ' renders without a LuCI/RPC exception', !/RPC call.*failed|SyntaxError|TypeError|Unable to execute/.test(body), { text_bytes: Buffer.byteLength(body) });
            if (filename.startsWith('hg1-')) {
                await page.screenshot({ path: path.join(output, filename + '.png'), fullPage: true });
                fs.writeFileSync(path.join(output, filename + '.html'), await page.content());
            }
        }
        await page.goto(base + 'admin/gpon', {waitUntil: 'domcontentloaded', timeout: 120000});
        await page.locator('.hg1-overview').waitFor();
        check('Opening GPON selects the connection overview', true);
        const gponMenu = page.locator('#topmenu > li').filter({has: page.locator('a.menu', {hasText: /^GPON$/})});
        const menuLabels = (await gponMenu.locator('ul > li > a').allTextContents()).map(s => s.trim());
        check('GPON navigation follows the setup workflow', JSON.stringify(menuLabels) === JSON.stringify([
            'Connection overview', 'Identity and optics', 'VLAN forwarding', 'Routed services'
        ]), {menu: menuLabels});
        const servicesMenu = page.locator('#topmenu > li').filter({has: page.locator('a.menu', {hasText: /^Services$/})});
        const serviceLabels = (await servicesMenu.locator('ul > li > a').allTextContents()).map(s => s.trim());
        check('Telemetry is listed under Services', serviceLabels.includes('Telemetry'), {menu: serviceLabels});
        check('Earlier routes do not duplicate the visible navigation', await page.locator('#topmenu a[href*="/hg1"]').count() === 0);
        await gponMenu.locator('a.menu').hover();
        await gponMenu.getByRole('link', {name: 'Identity and optics', exact: true}).click();
        await page.locator('#cbi-gpon').waitFor();
        check('The GPON menu opens the optical form', page.url().endsWith('/admin/gpon/optics'));
        const denied = await page.request.post(process.env.HG1_LUCI_URL + '/ubus', { data: {
            jsonrpc: '2.0', id: 1, method: 'call', params: ['0'.repeat(32), 'hg1', 'telemetry_get', {}]
        }});
        const deniedBody = await denied.json();
        check('Unauthenticated clients cannot read HG1 telemetry credentials',
            deniedBody.error?.code === -32002 || deniedBody.result?.[0] === 6);

        async function readConfig(config, section) {
            return page.evaluate(async ({config, section}) => {
                const rpc = await L.require('rpc');
                return rpc.declare({object: 'uci', method: 'get', params: ['config', 'section'], expect: {values: {}}})(config, section);
            }, {config, section});
        }
        async function apply() {
            // LuCI confirms the change and then reloads after apply_display.
            // Waiting only for its spinner races that reload and loses the next edit.
            await Promise.all([
                page.waitForNavigation({waitUntil: 'domcontentloaded', timeout: 240000}),
                page.locator('.cbi-button-apply:visible').filter({hasText: 'Save & Apply'}).click()
            ]);
            await page.locator('#view .cbi-map').first().waitFor();
        }
        async function navigate(url, map) {
            await page.goto(base + url, {waitUntil: 'domcontentloaded', timeout: 120000});
            await page.locator(map).waitFor();
        }

        async function editWan(protocol) {
            await navigate('admin/network/network', '#cbi-network');
            await page.locator('tr[data-sid="wan"]').getByRole('button', {name: 'Edit', exact: true}).click();
            const dialog = page.locator('.modal').last();
            await dialog.getByRole('link', {name: 'General Settings', exact: true}).click();
            const selector = dialog.getByLabel('Protocol', {exact: true});
            await selector.waitFor();
            const protocols = await selector.locator('option').evaluateAll(options => options.map(option => option.value));
            if (!protocols.includes(protocol))
                throw new Error(`WAN protocol ${protocol} is missing from the editor`);
            if (await selector.inputValue() !== protocol) {
                await selector.selectOption(protocol);
                await dialog.getByRole('button', {name: 'Switch protocol', exact: true}).click();
            }
            if (protocol === 'pppoe' || protocol === 'pppoe_half')
                await dialog.getByLabel('PAP/CHAP username', {exact: true}).waitFor();
            return dialog;
        }
        async function saveWan(dialog) {
            await dialog.getByRole('button', {name: 'Save', exact: true}).click();
            await dialog.waitFor({state: 'hidden'});
            await apply();
        }

        console.log('Saving PPPoE in the native interface editor');
        let wanDialog = await editWan('pppoe');
        await wanDialog.getByLabel('PAP/CHAP username', {exact: true}).fill('hg1-luci-lab');
        await wanDialog.getByLabel('PAP/CHAP password', {exact: true}).fill('synthetic-luci-only');
        await wanDialog.getByText('Advanced Settings', {exact: true}).click();
        await wanDialog.getByLabel('Obtain IPv6 address', {exact: true}).selectOption('1');
        await wanDialog.getByLabel('Override MTU', {exact: true}).last().fill('1492');
        await saveWan(wanDialog);
        let wan = await readConfig('network', 'wan');
        check('Interfaces saves the standard PPPoE credentials, MTU and IPv6 preference',
            wan.proto === 'pppoe' && wan.device === 'gpon0.20' && wan.username === 'hg1-luci-lab' &&
                wan.password === 'synthetic-luci-only' && wan.mtu === '1492' && wan.ipv6 === '1');

        await navigate('admin/gpon/vlan', '#cbi-hg1');
        await page.getByLabel('Operator VLAN rules', {exact: true}).selectOption('auto');
        await page.getByLabel('OMCI service endpoint', {exact: true}).filter({visible: true}).selectOption('11');
        const bridgeVlan = page.locator('[id="cbid.hg1.main.bridge_vlan"] input[type="text"]').first();
        await bridgeVlan.fill('400');
        await bridgeVlan.press('Enter');
        const serviceVlan = page.getByLabel('GPON service VLAN (OMCI)', {exact: true});
        check('The shared VLAN form carries the automatic GEM placeholder',
            await serviceVlan.getAttribute('placeholder') === 'Automatic from WAN device');
        await serviceVlan.fill('100');
        await apply();
        let service = await readConfig('hg1', 'main');
        check('The shared VLAN form saves operator handling, selective bridging and the service VID',
            service.omci_policy === 'auto' && service.omci_endpoint === '11' && service.bridge_vlan.includes('400') &&
            (await readConfig('gpon', 'identity')).service_vlan === '100');
        for (const mode of ['passthrough', 'router']) {
            await navigate('admin/gpon/vlan', '#cbi-hg1');
            await page.getByLabel('Forwarding mode', {exact: true}).selectOption(mode);
            const endpoint = page.getByLabel('OMCI service endpoint', {exact: true}).filter({visible: true});
            if (mode === 'passthrough') {
                check('Passthrough inherits the current Ethernet UNI preference', await endpoint.inputValue() === '11');
                await endpoint.selectOption('65535');
            }
            await apply();
            const settings = await readConfig('hg1', 'main');
            wan = await readConfig('network', 'wan');
            check('Switching GPON forwarding retains both endpoint preferences and the interface settings',
                settings.mode === mode && settings.passthrough_endpoint === '65535' && settings.omci_endpoint === '11' &&
                wan.username === 'hg1-luci-lab' && wan.password === 'synthetic-luci-only');
        }

        console.log('Saving PPPoE half bridge in the native interface editor');
        wanDialog = await editWan('pppoe_half');
        const client = wanDialog.getByLabel('Ethernet client MAC', {exact: true});
        await client.fill('02:12:34:56:78:9a');
        check('Half bridge uses the standard PPPoE credentials once', await wanDialog.getByLabel(
            'PAP/CHAP username', {exact: true}).inputValue() === 'hg1-luci-lab');
        await wanDialog.getByText('Advanced Settings', {exact: true}).click();
        check('IPv4-only half bridge hides the IPv6 controls', !(await wanDialog.getByLabel(
            'Obtain IPv6 address', {exact: true}).isVisible()));
        await saveWan(wanDialog);
        wan = await readConfig('network', 'wan');
        check('Interfaces stores half bridge and the Ethernet client on WAN',
            wan.proto === 'pppoe_half' && wan.half_bridge_mac === '02:12:34:56:78:9a' &&
            wan.ipv6 === '1' && wan.mtu === '1492' && wan.password === 'synthetic-luci-only' &&
            (await readConfig('hg1', 'main')).mode === 'router');
        await navigate('admin/gpon/overview', '.hg1-overview');
        check('The overview reports address sharing without the persistent-storage success banner',
            (await page.locator('.hg1-overview').innerText()).includes('Waiting to share an IPv4 address') &&
            !(await page.getByText(/Configuration is stored|Writable JFFS2 overlay mounted/).count()));
        wanDialog = await editWan('pppoe');
        check('Returning to routed PPPoE hides the half bridge client and retains credentials',
            !(await wanDialog.getByLabel('Ethernet client MAC', {exact: true}).isVisible()) &&
            await wanDialog.getByLabel('PAP/CHAP username', {exact: true}).inputValue() === 'hg1-luci-lab');
        await saveWan(wanDialog);
        wan = await readConfig('network', 'wan');
        check('The standard PPPoE protocol and IPv6 selection survived the round trip',
            wan.proto === 'pppoe' && wan.ipv6 === '1' && wan.mtu === '1492' &&
            wan.password === 'synthetic-luci-only' && wan.half_bridge_mac === '02:12:34:56:78:9a');

        console.log('Saving separate routed services through LuCI');
        await navigate('admin/gpon/services', '#cbi-hg1_services');
        const voice = page.locator('#cbi-hg1_services-voice');
        const iptv = page.locator('#cbi-hg1_services-iptv');
        await voice.locator('input[data-widget-id="widget.cbid.hg1_services.voice.enabled"]').check();
        await voice.getByLabel('Voice VLAN', {exact: true}).fill('40');
        await voice.getByLabel('Address method', {exact: true}).selectOption('static');
        await voice.getByLabel('IPv4 address and prefix', {exact: true}).fill('198.18.40.2/24');
        await voice.getByLabel('IPv4 gateway', {exact: true}).fill('198.18.40.1');
        const destination = voice.locator('[id="cbid.hg1_services.voice.route"] input[type="text"]').first();
        await destination.fill('198.18.41.8/32');
        await destination.press('Enter');
        await iptv.locator('input[data-widget-id="widget.cbid.hg1_services.iptv.enabled"]').check();
        await iptv.getByLabel('IGMP membership VLAN', {exact: true}).fill('60');
        await iptv.getByLabel('Multicast data VLAN', {exact: true}).fill('70');
        await iptv.getByLabel('Address method', {exact: true}).selectOption('static');
        await iptv.getByLabel('IPv4 address and prefix', {exact: true}).fill('198.18.60.2/24');
        await apply();
        const voiceConfig = await readConfig('hg1_services', 'voice');
        const iptvConfig = await readConfig('hg1_services', 'iptv');
        const wanAfterServices = await readConfig('network', 'wan');
        check('LuCI stores the voice address and destination separately from PPPoE',
            voiceConfig.enabled === '1' && voiceConfig.vid === '40' && voiceConfig.proto === 'static' &&
            voiceConfig.address === '198.18.40.2/24' && voiceConfig.route.includes('198.18.41.8/32') &&
            wanAfterServices.proto === 'pppoe' && wanAfterServices.device === 'gpon0.20');
        check('LuCI stores distinct IGMP and multicast data VLANs',
            iptvConfig.enabled === '1' && iptvConfig.membership_vid === '60' && iptvConfig.data_vid === '70' &&
            iptvConfig.address === '198.18.60.2/24');

        console.log('Saving optical identity through LuCI');
        await navigate('admin/gpon/optics', '#cbi-gpon');
        await page.getByLabel('Identity source', {exact: true}).selectOption('manual');
        testingInvalidSerial = true;
        await page.getByLabel('GPON serial number', {exact: true}).fill('bad-serial');
        await page.getByRole('button', {name: 'Save', exact: true}).click();
        await page.waitForTimeout(300);
        check('LuCI rejects a malformed GPON serial before saving',
            (await readConfig('gpon', 'identity')).sn !== 'bad-serial' &&
            await page.locator('.modal').getByText('Expected a serial such as TEST01234567.', {exact: false}).isVisible());
        await page.getByRole('button', {name: 'Dismiss', exact: true}).click();
        testingInvalidSerial = false;
        await page.getByLabel('GPON serial number', {exact: true}).fill('TEST01234567');
        await page.getByLabel('OMCI vendor ID', {exact: true}).fill('TEST');
        await page.getByLabel('Hardware version', {exact: true}).fill('LabRev1');
        await page.getByLabel('Software version 0', {exact: true}).fill('LabImage0');
        await page.getByLabel('Software version 1', {exact: true}).fill('LabImage1');
        await page.getByLabel('PLOAM password source', {exact: true}).selectOption('custom');
        await page.getByLabel('PLOAM password', {exact: true}).fill('1234567890');
        await page.getByLabel('LOID', {exact: true}).fill('synthetic-loid');
        await page.getByLabel('LOID password', {exact: true}).fill('test-pass');
        await page.getByLabel('OLT compatibility mode', {exact: true}).selectOption('zte');
        const fakeOk = page.locator('#cbi-gpon input[data-widget-id="widget.cbid.gpon.identity.fake_ok"]');
        check('OMCI Fake OK is off by default', !(await fakeOk.isChecked()));
        await fakeOk.check();
        await page.getByLabel('OMCC version', {exact: true}).selectOption('162');
        await apply();
        const identity = await readConfig('gpon', 'identity');
        check('LuCI commits the requested GPON identity and OLT settings', identity.source === 'manual' &&
            identity.sn === 'TEST01234567' && identity.loid === 'synthetic-loid' && identity.farend === 'zte' && identity.omcc_version === '162' &&
            identity.ploam_mode === 'custom' && identity.ploam_passwd === '1234567890');
        check('LuCI saves each advertised identity field and OMCI Fake OK', identity.vendor_id === 'TEST' &&
            identity.hw_ver === 'LabRev1' && identity.sw_ver1 === 'LabImage0' && identity.sw_ver2 === 'LabImage1' && identity.fake_ok === '1');
        await navigate('admin/gpon/optics', '#cbi-gpon');
        await page.getByLabel('PLOAM password source', {exact: true}).selectOption('empty');
        await apply();
        const emptyPassword = await readConfig('gpon', 'identity');
        check('LuCI saves an explicit empty password without reusing the retained value',
            emptyPassword.ploam_mode === 'empty' && emptyPassword.ploam_passwd === '1234567890');

        console.log('Saving telemetry through LuCI while delivery stays disabled');
        await navigate('admin/services/telemetry', '#cbi-ont_mongoose');
        await page.getByLabel('Station identifier', {exact: true}).fill('HG1-LUCI-LAB');
        await page.getByRole('button', {name: 'Save', exact: true}).click();
        await page.waitForTimeout(700);
        const telemetry = await page.evaluate(async () => {
            const rpc = await L.require('rpc');
            return rpc.declare({object: 'hg1', method: 'telemetry_get', expect: {values: {}}})();
        });
        check('LuCI stores telemetry settings without enabling delivery', telemetry.SN === 'HG1-LUCI-LAB' && telemetry.ENABLED === '0');
        console.log('Saving VLAN translation through LuCI');
        await navigate('admin/gpon/vlan', '#cbi-hg1');
        await page.getByRole('button', {name: 'Add', exact: true}).click();
        await page.locator('.modal').getByLabel('Destination', {exact: true}).selectOption('ipv4_multicast');
        await page.getByLabel('Received outer VID', {exact: true}).fill('100');
        await page.getByLabel('New VID', {exact: true}).fill('200');
        await page.locator('.modal').getByRole('button', {name: 'Save', exact: true}).click();
        await apply();
        const vlanRules = await page.evaluate(async () => {
            const rpc = await L.require('rpc');
            const all = await rpc.declare({object: 'uci', method: 'get', params: ['config'], expect: {values: {}}})('hg1');
            return Object.values(all).filter(v => v['.type'] === 'vlan_rule');
        });
        check('LuCI commits a VLAN translation rule', vlanRules.length === 1 && vlanRules[0].direction === 'downstream' &&
            vlanRules[0].outer_vid === '100' && vlanRules[0].new_vid === '200' && vlanRules[0].operation === 'retag_outer' && vlanRules[0].destination === 'ipv4_multicast');
        await page.getByRole('button', {name: 'Add', exact: true}).click();
        await page.getByLabel('Direction', {exact: true}).selectOption('upstream');
        await page.locator('.modal').getByLabel('Destination', {exact: true}).selectOption('ipv6_multicast');
        await page.getByLabel('Received tags', {exact: true}).selectOption('2');
        await page.getByLabel('Received outer VID', {exact: true}).fill('500');
        await page.getByLabel('Received inner VID', {exact: true}).fill('200');
        await page.getByLabel('Operation', {exact: true}).selectOption('retag_inner');
        await page.getByLabel('New VID', {exact: true}).fill('20');
        await page.locator('.modal').getByRole('button', {name: 'Save', exact: true}).click();
        await apply();
        console.log('Checking the visual overview against the saved rule');
        await navigate('admin/gpon/overview', '.hg1-overview');
        const rule = page.locator('.hg1-rule').first();
        await rule.waitFor();
        check('Overview shows the saved translation and keeps unobserved GPON state unavailable',
            (await rule.innerText()).includes('VLAN 100') && (await rule.innerText()).includes('VLAN 200') &&
            (await rule.innerText()).includes('Pending application') &&
            (await page.locator('.hg1-cards .hg1-card').first().innerText()).includes('Unavailable'));
        const innerRule = page.locator('.hg1-rule').nth(1);
        const ends = innerRule.locator('.hg1-end');
        check('Overview places an upstream QinQ retag on the correct sides',
            (await innerRule.innerText()).includes('Local network to GPON') &&
            (await ends.nth(0).innerText()).includes('VLAN 20\n') &&
            (await ends.nth(1).innerText()).includes('VLAN 200\n') &&
            (await ends.nth(0).innerText()).includes('VLAN 500') &&
            (await ends.nth(1).innerText()).includes('VLAN 500'));
        for (const dark of [false, true]) {
            await page.evaluate(value => document.documentElement.setAttribute('data-darkmode', String(value)), dark);
            await page.screenshot({path: path.join(output, 'hg1-overview-' + (dark ? 'dark' : 'light') + '.png'), fullPage: true});
        }
        await page.setViewportSize({width: 390, height: 844});
        check('Overview fits a narrow screen without horizontal overflow', await page.evaluate(() => {
            const box = document.querySelector('.hg1-overview');
            return box.scrollWidth <= box.clientWidth + 1 && document.documentElement.scrollWidth <= window.innerWidth + 1;
        }));
        await page.screenshot({path: path.join(output, 'hg1-overview-mobile.png'), fullPage: true});
        if (process.env.HG1_SERVICE_FIXTURE) {
            const fixture = JSON.parse(fs.readFileSync(process.env.HG1_SERVICE_FIXTURE, 'utf8'));
            if (!fixture.compiled || fixture.packet_engine_active || fixture.routes.length !== 1 || fixture.routes[0].gem !== 500)
                throw new Error('Unexpected synthetic service fixture');
            let injected = 0;
            // LuCI appends /object.method for batched calls. A single glob
            // star does not match that slash, so match the endpoint boundary.
            const endpoint = /\/ubus(?:[/?]|$)/;
            report.synthetic_service_injections = 0;
            await page.route(endpoint, async route => {
                const request = route.request().postDataJSON();
                const requests = Array.isArray(request) ? request : [request];
                const ids = requests.filter(r => r?.method === 'call' && r.params?.[1] === 'hg1' && r.params?.[2] === 'overview').map(r => r.id);
                if (!ids.length) return route.continue();
                const response = await route.fetch();
                const body = await response.json();
                for (const answer of Array.isArray(body) ? body : [body]) {
                    if (ids.includes(answer.id) && answer.result?.[0] === 0 && answer.result?.[1]) {
                        answer.result[1].services = fixture;
                        injected++;
                        report.synthetic_service_injections = injected;
                    }
                }
                await route.fulfill({response, json: body});
            });
            await page.setViewportSize({width: 1366, height: 1000});
            await navigate('admin/gpon/overview', '.hg1-overview');
            await page.getByText('Provisioned; policy not installed', {exact: true}).waitFor();
            const text = await page.locator('.hg1-overview').innerText();
            check('Synthetic production-formatted OMCI service renders as provisioned, not installed',
                injected > 0 && text.includes('GEM 500') && text.includes('VEIP') &&
                text.includes('Provisioned; policy not installed'), {synthetic: true});
            await page.evaluate(() => {
                const note = document.createElement('p');
                note.textContent = 'Synthetic service snapshot for browser validation; no OLT is connected.';
                document.querySelector('.hg1-overview').prepend(note);
            });
            await page.screenshot({path: path.join(output, 'hg1-services-synthetic.png'), fullPage: true});
            await page.setViewportSize({width: 390, height: 844});
            check('Synthetic provisioned service fits the narrow-screen layout', await page.evaluate(() => {
                const box = document.querySelector('.hg1-overview');
                return box.scrollWidth <= box.clientWidth + 1 && document.documentElement.scrollWidth <= window.innerWidth + 1;
            }), {synthetic: true});
            await page.screenshot({path: path.join(output, 'hg1-services-synthetic-mobile.png'), fullPage: true});
            // A LuCI poll can still be awaiting route.fetch(). Remove the
            // interceptor and finish those callbacks before closing its page.
            await page.unrouteAll({ behavior: 'wait' });
        }
        check('No browser JavaScript exceptions', report.javascript_errors.length === 0);
        report.status = 'PASS';
    } catch (error) {
        report.status = 'FAIL';
        report.error = String(error);
        report.url = page.url();
        report.visible_error = (await page.locator('body').innerText().catch(() => '')).slice(0, 8000);
        await page.screenshot({ path: path.join(output, 'failure.png'), fullPage: true }).catch(() => {});
        fs.writeFileSync(path.join(output, 'failure.html'), await page.content().catch(() => ''));
        process.exitCode = 1;
    } finally {
        try {
            await page.unrouteAll({ behavior: 'wait' });
            await context.close();
            await browser.close();
        } catch (error) {
            report.status = 'FAIL';
            report.teardown_error = String(error);
            process.exitCode = 1;
        }
        fs.writeFileSync(path.join(output, 'browser.json'), JSON.stringify(report, null, 2) + '\n');
    }
})();

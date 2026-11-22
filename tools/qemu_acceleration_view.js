'use strict';

const [playwright, executablePath, port, phase] = process.argv.slice(2);
const { chromium } = require(playwright);

(async () => {
    const browser = await chromium.launch({ executablePath, headless: true,
        args: ['--no-sandbox', '--disable-dev-shm-usage'] });
    try {
        const context = await browser.newContext({ ignoreHTTPSErrors: true });
        const page = await context.newPage();
        page.setDefaultTimeout(60000);
        await page.goto('https://127.0.0.1:' + port + '/cgi-bin/luci/admin/gpon/overview');
        await page.locator('input[name="luci_username"]').fill('root');
        await page.getByRole('button', { name: 'Log in', exact: true }).click();
        const selection = phase === 'legacy-policy' ? 'The saved configuration requests hardware flow offload.' :
            'The applied policy requested hardware flow offload.';
        await page.getByText(selection, { exact: false }).first().waitFor();
        const detail = await page.getByText(selection, { exact: false }).first().innerText();
        if (!detail.includes('The firewall enables software flow offload.') ||
            (phase === 'current-policy' && !detail.includes('Automatic OMCI rules keep routed traffic in software.')) ||
            (phase === 'legacy-policy' && detail.includes('The applied policy requested')))
            throw new Error('Unexpected forwarding policy: ' + detail);
        console.log(JSON.stringify({ phase, text: detail }));
    } finally {
        await browser.close();
    }
})().catch(error => { console.error(error); process.exitCode=1; });

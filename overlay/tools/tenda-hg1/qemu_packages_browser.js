/* Upload real signed package upgrades through the installed LuCI application. */
'use strict';
const fs = require('fs');
const path = require('path');
const { chromium } = require(process.env.HG1_PLAYWRIGHT_MODULE);
(async () => {
    const report = {status: 'RUNNING', uploads: [], javascript_errors: []};
    const browser = process.env.HG1_BROWSER_CDP
        ? await chromium.connectOverCDP(process.env.HG1_BROWSER_CDP)
        : await chromium.launch({executablePath: process.env.HG1_BROWSER, args: ['--no-sandbox']});
    const context = await browser.newContext({ignoreHTTPSErrors: true});
    const page = await context.newPage();
    page.setDefaultTimeout(120000);
    page.on('pageerror', error => report.javascript_errors.push(String(error)));
    try {
        await page.goto(process.env.HG1_LUCI_URL + '/cgi-bin/luci/admin/system/package-manager');
        await page.locator('input[name="luci_username"]').fill('root');
        await page.locator('input[name="luci_password"]').fill('');
        await page.getByRole('button', {name: 'Log in', exact: true}).click();
        for (const filename of JSON.parse(process.env.HG1_PACKAGE_FILES)) {
            console.log('Upload ' + path.basename(filename));
            await page.getByRole('button', {name: 'Upload Package…', exact: true}).click();
            await page.locator('input[type="file"]').setInputFiles(filename);
            await page.locator('.modal').getByText('Upload', {exact: true}).click();
            await page.locator('.modal [data-command="install"]').click();
            await page.locator('.modal').getByText('Dismiss', {exact: true}).waitFor();
            const message = await page.locator('.modal').innerText();
            report.uploads.push({file: path.basename(filename), result: message});
            if (/failed with code|UNTRUSTED|ERROR:|Unable to execute/.test(message) || !/Upgrading/.test(message))
                throw new Error('Expected a real signed upgrade: ' + message);
            await page.locator('.modal').getByText('Dismiss', {exact: true}).click();
            await page.waitForFunction(() => !document.querySelector('#view .spinning'));
        }
        if (report.javascript_errors.length) throw new Error('Unexpected JavaScript errors');
        await page.screenshot({path: path.join(process.env.HG1_PACKAGE_OUTPUT, 'software.png'), fullPage: true});
        report.status = 'PASS';
    } catch (error) {
        report.status = 'FAIL';
        report.error = String(error);
        await page.screenshot({path: path.join(process.env.HG1_PACKAGE_OUTPUT, 'failure.png'), fullPage: true});
        process.exitCode = 1;
    } finally {
        fs.writeFileSync(path.join(process.env.HG1_PACKAGE_OUTPUT, 'browser-packages.json'), JSON.stringify(report, null, 2) + '\n');
        await context.close();
        await browser.close();
    }
})();

const fs = require('node:fs/promises');
const path = require('node:path');
const vscode = require('vscode');

const taskName = 'LoRa SIL: compilar, testar e medir cobertura';

const defaultSuites = [
    {
        name: 'Sim.c',
        tests: [
            { name: 'Sim_TestGpioHalStubs' },
            { name: 'Sim_TestDebugUartProtocol' },
            { name: 'Sim_TestSx126xProtocol' },
            { name: 'Sim_TestAtProtocolViaCtrl' }
        ]
    },
    {
        name: 'IrqSim.c',
        tests: [
            { name: 'IrqSim_TestSpiCompletion' },
            { name: 'IrqSim_TestUartCompletion' },
            { name: 'IrqSim_TestSpiEnumControls' }
        ]
    }
];

function runTask(task, token) {
    return new Promise((resolve, reject) => {
        let execution;
        const finish = vscode.tasks.onDidEndTaskProcess(event => {
            if (event.execution === execution) {
                cleanup();
                resolve(event.exitCode);
            }
        });
        const cancel = token.onCancellationRequested(() => execution?.terminate());
        function cleanup() {
            finish.dispose();
            cancel.dispose();
        }
        vscode.tasks.executeTask(task).then(result => {
            execution = result;
            if (token.isCancellationRequested) execution.terminate();
        }, error => {
            cleanup();
            reject(error);
        });
    });
}

function readLcov(text, root) {
    const files = [];
    let current;
    for (const line of text.split(/\r?\n/)) {
        if (line.startsWith('SF:')) {
            current = { uri: vscode.Uri.file(path.resolve(root, line.slice(3))), lines: [] };
            files.push(current);
        } else if (current && line.startsWith('DA:')) {
            const [number, hits] = line.slice(3).split(',').map(Number);
            if (Number.isInteger(number) && number > 0 && Number.isInteger(hits) && hits >= 0) {
                current.lines.push(new vscode.StatementCoverage(hits, new vscode.Position(number - 1, 0)));
            }
        } else if (line === 'end_of_record') {
            current = undefined;
        }
    }
    return files.filter(file => file.lines.length);
}

function populateSuites(controller, rootItem, rootUri, suites) {
    const simUri = vscode.Uri.joinPath(rootUri, 'App', 'Tests', 'Sil', 'Sim.c');
    const irqUri = vscode.Uri.joinPath(rootUri, 'App', 'Tests', 'Sil', 'IrqSim.c');
    rootItem.children.replace([]);
    const map = new Map();
    for (const suite of suites) {
        const suiteUri = suite.name.toLowerCase().includes('irqsim') ? irqUri : simUri;
        const suiteId = `suite:${suite.name}`;
        const suiteItem = controller.createTestItem(suiteId, suite.name, suiteUri);
        for (const test of suite.tests || []) {
            const testId = `test:${suite.name}::${test.name}`;
            const testItem = controller.createTestItem(testId, test.name, suiteUri);
            if (Number.isInteger(test.line) && test.line > 0) {
                testItem.range = new vscode.Range(test.line - 1, 0, test.line - 1, 0);
            }
            suiteItem.children.add(testItem);
            map.set(testId, testItem);
        }
        rootItem.children.add(suiteItem);
    }
    return map;
}

async function activate(context) {
    const root = vscode.workspace.workspaceFolders?.find(folder =>
        folder.uri.scheme === 'file' && folder.uri.fsPath);
    if (!root) return;
    try {
        await fs.access(path.join(root.uri.fsPath, 'MDK-ARM', 'LoRa.uvprojx'));
    } catch {
        return;
    }

    const controller = vscode.tests.createTestController('lora-sil', 'LoRa Unity SIL');
    context.subscriptions.push(controller);
    const rootItem = controller.createTestItem('sil', 'SIL — Keil + Unity',
        vscode.Uri.joinPath(root.uri, 'App', 'Tests', 'Sil', 'Sim.c'));
    controller.items.add(rootItem);

    const coverageDetails = new WeakMap();
    const outputDir = path.join(root.uri.fsPath, 'MDK-ARM', 'LoRa_SIL');
    const resultsPath = path.join(outputDir, 'unity-results.json');
    let testMap = populateSuites(controller, rootItem, root.uri, defaultSuites);

    try {
        const initial = JSON.parse(await fs.readFile(resultsPath, 'utf8'));
        if (Array.isArray(initial.suites) && initial.suites.length) {
            testMap = populateSuites(controller, rootItem, root.uri, initial.suites);
        }
    } catch {
        /* Use defaultSuites until first run generates unity-results.json */
    }

    let running = false;

    async function execute(request, token, showCoverage) {
        const run = controller.createTestRun(request);
        if (running || token.isCancellationRequested) {
            if (running) run.appendOutput('O build SIL ja esta em execucao.\r\n');
            run.skipped(rootItem);
            run.end();
            return;
        }

        running = true;
        run.started(rootItem);
        for (const item of testMap.values()) run.started(item);
        const start = Date.now();
        try {
            const tasks = await vscode.tasks.fetchTasks();
            const task = tasks.find(candidate => candidate.name === taskName
                && candidate.scope?.uri?.toString() === root.uri.toString());
            if (!task) throw new Error('Tarefa LoRa SIL em falta em .vscode/tasks.json.');

            const exit = await runTask(task, token);
            const log = await fs.readFile(path.join(outputDir, 'LoRa_SIL-build.log'), 'utf8').catch(() => '');
            if (log) run.appendOutput(log.replace(/\r?\n/g, '\r\n'));
            if (token.isCancellationRequested) {
                run.skipped(rootItem);
                return;
            }

            let results = null;
            try {
                results = JSON.parse(await fs.readFile(resultsPath, 'utf8'));
            } catch {
                results = null;
            }

            const elapsed = Date.now() - start;
            if (results && Array.isArray(results.suites)) {
                testMap = populateSuites(controller, rootItem, root.uri, results.suites);
                for (const suite of results.suites) {
                    for (const test of suite.tests || []) {
                        const testItem = testMap.get(`test:${suite.name}::${test.name}`);
                        if (!testItem) continue;
                        if (test.passed) {
                            run.passed(testItem);
                        } else if (test.status === 'IGNORE') {
                            run.skipped(testItem);
                        } else {
                            const msg = test.message
                                ? `${test.file}:${test.line} — ${test.message}`
                                : `${test.file}:${test.line} FAILED`;
                            run.failed(testItem, new vscode.TestMessage(msg));
                        }
                    }
                }
            }

            if (exit !== 0) {
                throw new Error(`Build ou teste SIL falhou (codigo ${exit ?? 'desconhecido'}).`);
            }

            if (showCoverage) {
                const coverageText = await fs.readFile(path.join(outputDir, 'lcov.info'), 'utf8');
                const files = readLcov(coverageText, root.uri.fsPath);
                if (!files.length) throw new Error('O relatorio LCOV nao tem linhas de cobertura.');
                for (const file of files) {
                    const covered = file.lines.filter(line => line.executed > 0).length;
                    const summary = new vscode.FileCoverage(file.uri, { covered, total: file.lines.length });
                    coverageDetails.set(summary, file.lines);
                    run.addCoverage(summary);
                }
            }
            run.passed(rootItem, elapsed);
        } catch (error) {
            run.failed(rootItem, new vscode.TestMessage(error.message), Date.now() - start);
        } finally {
            running = false;
            run.end();
        }
    }

    controller.createRunProfile('Executar SIL (Unity)', vscode.TestRunProfileKind.Run,
        (request, token) => execute(request, token, false), true);
    const profile = controller.createRunProfile('Executar SIL com cobertura', vscode.TestRunProfileKind.Coverage,
        (request, token) => execute(request, token, true), true);
    profile.loadDetailedCoverage = async (_run, coverage) => coverageDetails.get(coverage) ?? [];
}

module.exports = { activate };

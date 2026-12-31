// JavaScript for Automation runs with the system Foundation framework.
ObjC.import('Foundation')

const graphite = {
    Background: '191a1a',
    Foreground: 'f2edda',
    Bold: 'fff9ea',
    Cursor: '98e2ba',
    'Cursor Text': '0e2723',
    Selection: '83dbcf',
    'Selected Text': '0e2723',
    Link: '96cfff'
}
const ansi = [
    '0e2723', 'ff9787', '98e2ba', 'ffd08a', '96cfff', 'd9b2ed', '83dbcf', 'f2edda',
    'b6bdb9', 'ffaca0', 'b5efc9', 'ffe2ab', 'b6dcff', 'edc9ff', 'a4eee1', 'fff9ea'
]

function color(hex) {
    const component = i => parseInt(hex.slice(i, i + 2), 16) / 255
    return {
        'Color Space': 'sRGB', 'Alpha Component': 1,
        'Red Component': component(0), 'Green Component': component(2), 'Blue Component': component(4)
    }
}

function run([source, folder, mode]) {
    const data = $.NSData.dataWithContentsOfFile(source)
    const doc = JSON.parse(ObjC.unwrap($.NSString.alloc.initWithDataEncoding(data, $.NSUTF8StringEncoding)))
    const profile = doc.Profiles[0]
    const light = {}
    const dark = {}
    for (const key of Object.keys(profile)) {
        if (key.endsWith(' Color') || ['Minimum Contrast', 'Use Bright Bold', 'Brighten Bold Text'].includes(key)) {
            light[key] = profile[key + ' (Light)'] ?? profile[key]
        }
    }
    // ANSI black is the inverse ink for selection bars in mc and htop.
    light['Ansi 0 Color'] = color('fffdf1')
    for (const name of Object.keys(graphite)) dark[name + ' Color'] = color(graphite[name])
    ansi.forEach((hex, i) => { dark['Ansi ' + i + ' Color'] = color(hex) })
    dark['Minimum Contrast'] = 0.35
    const auto = mode === 'system'
    const graphiteOn = mode === 'dark' || (auto && ObjC.unwrap($.NSUserDefaults.standardUserDefaults.stringForKey('AppleInterfaceStyle')) === 'Dark')
    for (const key of Object.keys(light)) {
        profile[key + ' (Light)'] = light[key]
        profile[key + ' (Dark)'] = dark[key] ?? light[key]
        profile[key] = profile[key + (graphiteOn ? ' (Dark)' : ' (Light)')]
    }
    profile['Use Separate Colors for Light and Dark Mode'] = auto
    profile['Background Image Location'] = folder + (graphiteOn ? '/Graphite-60.png' : '/Greenbar-60.png')
    return JSON.stringify(doc, null, 2)
}

'use strict';
'require view';
'require form';
'require fs';
'require poll';
'require rpc';
'require uci';
'require tools.widgets as widgets';

const callServiceList = rpc.declare({
	object: 'service',
	method: 'list',
	params: [ 'name' ],
	expect: { '': {} }
});

function getStatus() {
	return Promise.all([
		L.resolveDefault(callServiceList('wifiman-speedtest'), {}),
		L.resolveDefault(fs.read('/tmp/run/wifiman-speedtest.json'), '')
	]).then(function(res) {
		const instances = (res[0]['wifiman-speedtest'] || {}).instances || {};
		let counters = {};

		try { counters = JSON.parse(res[1]); } catch (e) {}

		return {
			running: Object.keys(instances).some(function(k) { return instances[k].running; }),
			connections: counters.connections || 0,
			down: counters.down_kbps || 0,
			up: counters.up_kbps || 0,
			sent: counters.sent || 0,
			received: counters.received || 0
		};
	});
}

// The app's DNS check looks up a name under this one. The answer is always
// 192.0.2.0, which the rebind protection of dnsmasq drops.
const checkDomain = 'wifiman.ubncloud.com';

function rebindDomains(section) {
	return L.toArray(section.rebind_domain);
}

function dnsCheckAllowed() {
	return uci.sections('dhcp', 'dnsmasq').every(function(section) {
		return rebindDomains(section).includes(checkDomain);
	});
}

function allowDnsCheck(allow) {
	uci.sections('dhcp', 'dnsmasq').forEach(function(section) {
		const others = rebindDomains(section).filter(function(name) { return name != checkDomain; });

		if (allow)
			uci.set('dhcp', section['.name'], 'rebind_domain', others.concat(checkDomain));
		else if (others.length)
			uci.set('dhcp', section['.name'], 'rebind_domain', others);
		else
			uci.unset('dhcp', section['.name'], 'rebind_domain');
	});
}

function mbit(kbps) {
	return (kbps / 1000).toFixed(kbps < 100000 ? 1 : 0) + ' Mbit/s';
}

return view.extend({
	load: function() {
		return Promise.all([ getStatus(), L.resolveDefault(uci.load('dhcp')) ]);
	},

	paint: function(s) {
		this.cells.state.textContent = s.running ? _('Running') : _('Not running');
		this.cells.connections.textContent = s.running ? s.connections : '-';
		this.cells.speed.textContent = s.running
			? _('%s to clients, %s from clients').format(mbit(s.down), mbit(s.up)) : '-';
		this.cells.total.textContent = s.running
			? _('%s sent, %s received').format('%1024.1mB'.format(s.sent), '%1024.1mB'.format(s.received)) : '-';
	},

	renderStatus: function(status) {
		const self = this;
		const row = function(title, key) {
			self.cells[key] = E('td', { 'class': 'td left' });
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left', 'width': '33%' }, title), self.cells[key]
			]);
		};

		self.cells = {};
		const table = E('table', { 'class': 'table' }, [
			row(_('Service'), 'state'),
			row(_('Open connections'), 'connections'),
			row(_('Speed now'), 'speed'),
			row(_('Since the service started'), 'total')
		]);
		self.paint(status);
		poll.add(function() { return getStatus().then(L.bind(self.paint, self)); }, 2);
		return E('div', { 'class': 'cbi-section' }, [ E('h3', _('Status')), table ]);
	},

	render: function(data) {
		const self = this;
		const status = data[0];
		const m = new form.Map('wifiman-speedtest', _('WiFiman Speed Test'),
			_('Lets the Signal tab of the WiFiman app show live throughput to this router. Connect the phone to one of the chosen networks and open the tab. While it is open, the test uses as much Wi-Fi capacity as it can get.'));
		const s = m.section(form.NamedSection, 'main', 'wifiman-speedtest', _('Settings'));
		let o;

		o = s.option(form.Flag, 'enabled', _('Enable'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(widgets.NetworkSelect, 'interface', _('Networks'),
			_('Networks that may use the test. The app only finds it on the router that is the default gateway of the phone. Do not choose the WAN.'));
		o.multiple = true;
		o.nocreate = true;
		o.rmempty = false;

		o = s.option(form.Value, 'max_connections', _('Most connections at a time'),
			_('One phone opens several.'));
		o.datatype = 'range(1,256)';
		o.placeholder = '32';

		if (uci.sections('dhcp', 'dnsmasq').length) {
			m.chain('dhcp');
			o = s.option(form.Flag, 'dns_check', _('Allow the DNS check of the app'),
				_('Turn this on if the Latency tab of the app is red and shows "DNS Latency: N/A". It lets %s through the DNS rebind protection, which stays on for all other names. This is saved in the DHCP and DNS settings of the router.').format('<code>' + checkDomain + '</code>'));
			o.rmempty = false;
			o.load = function() { return dnsCheckAllowed() ? '1' : '0'; };
			o.write = function(section_id, value) { allowDnsCheck(value == '1'); };
			o.remove = function() { allowDnsCheck(false); };
		}

		return m.render().then(function(node) {
			node.insertBefore(self.renderStatus(status), node.querySelector('.cbi-section'));
			return node;
		});
	}
});

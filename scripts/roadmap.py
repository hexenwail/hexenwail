"""Mirror public Hexenwail issues and PRs into the organization roadmap via gh."""
import argparse
from datetime import datetime, timedelta, timezone
import json
import subprocess


REPO = 'hexenwail/hexenwail'
PROJECT = 'organization(login:"hexenwail"){projectV2(number:1)'
COMMON = '''id number closed closedAt repository{nameWithOwner}
    labels(first:100){nodes{name}} milestone{dueOn}
    reactions(content:THUMBS_UP){totalCount}'''
ISSUE = COMMON + ''' closedByPullRequestsReferences(first:100,includeClosedPrs:false){
    nodes{isDraft repository{nameWithOwner}}}'''
PR = COMMON + ' isDraft'
PAGE = 'pageInfo{hasNextPage endCursor}'
ITEM = '''id isArchived content{...on Issue{%s} ...on PullRequest{%s}}
    fieldValues(first:40){nodes{
      ...on ProjectV2ItemFieldSingleSelectValue{name field{...on ProjectV2FieldCommon{name}}}
      ...on ProjectV2ItemFieldNumberValue{number field{...on ProjectV2FieldCommon{name}}}
      ...on ProjectV2ItemFieldDateValue{date field{...on ProjectV2FieldCommon{name}}}
    }}''' % (ISSUE, PR)


def graphql(query, **variables):
    result = subprocess.run(['gh', 'api', 'graphql', '--input', '-'],
                            input=json.dumps(dict(query=query, variables=variables)),
                            text=True, stdout=subprocess.PIPE, check=True)
    return json.loads(result.stdout)['data']


def pages(path, connection, selection, filters=''):
    cursor = None
    query = ('query($after:String){' + path + '{' + connection +
             '(' + filters + 'first:40,after:$after){' + PAGE + ' nodes{' + selection + '}}}' +
             '}' * path.count('{') + '}')
    while True:
        data = graphql(query, after=cursor)
        while 'nodes' not in data:
            data = next(iter(data.values()))
        yield from data['nodes']
        if not data['pageInfo']['hasNextPage']:
            break
        cursor = data['pageInfo']['endCursor']


def status(content, labels):
    if content['closed']:
        return 'Completed'
    if 'isDraft' in content:
        return 'In Progress' if content['isDraft'] else 'In Review'
    linked = [pr for pr in content['closedByPullRequestsReferences']['nodes']
              if pr['repository']['nameWithOwner'] == REPO]
    if linked:
        return 'In Progress' if all(pr['isDraft'] for pr in linked) else 'In Review'
    if 'needs-info' in labels:
        return 'Needs Info'
    if content['milestone']:
        return 'Scheduled'
    for label, column in [('bug', 'Bugs'), ('planned', 'Planned'), ('voting', 'Voting')]:
        if label in labels:
            return column
    return 'New'


def values(content, old, today):
    labels = {label['name'] for label in content['labels']['nodes']}
    column = status(content, labels)
    fields = {'Status': column, 'Community votes': content['reactions']['totalCount']}
    for label, priority in [('P0', 'Critical'), ('P1', 'High'), ('P2', 'Low'),
                            ('P3', 'Low'), ('P4', 'Backlog')]:
        if label in labels:
            fields['Priority'] = priority
            break
    else:
        fields['Priority'] = 'Medium'
    for names, component in [('rust', 'Engine'), ('rendering models', 'Rendering'),
                             ('gamecode', 'Gamecode'), ('networking', 'Multiplayer'),
                             ('menu', 'UI'), ('audio', 'Audio'), ('website', 'Web'),
                             ('build dependencies', 'Tooling'), ('physics input quake', 'Engine')]:
        if labels.intersection(names.split()):
            fields['Component'] = component
            break
    else:
        fields['Component'] = None
    if column in ('In Progress', 'In Review') and not old.get('Start date'):
        fields['Start date'] = today
    due = (content['milestone'] or {}).get('dueOn')
    fields['Target date'] = due[:10] if due else None
    return {key: value for key, value in fields.items() if old.get(key) != value}


def mutation(name, **args):
    # Only IDs, option IDs, ISO dates and counts enter the generated mutation.
    def literal(value):
        if isinstance(value, dict):
            return '{' + ','.join(k + ':' + literal(v) for k, v in value.items()) + '}'
        return json.dumps(value)
    return name + '(input:' + literal(args) + ')'


def apply(changes, dry_run, selection='clientMutationId'):
    results = []
    if not dry_run:
        for i in range(0, len(changes), 20):
            batch = ' '.join(f'm{n}:{m}{{{selection}}}' for n, m in enumerate(changes[i:i+20]))
            results.extend(graphql('mutation{' + batch + '}').values())
    return results


def main(dry_run):
    now = datetime.now(timezone.utc)
    project = graphql('{' + PROJECT + '''{id fields(first:60){nodes{
        ...on ProjectV2FieldCommon{id name dataType}
        ...on ProjectV2SingleSelectField{options{id name}}
    }}}}}''')['organization']['projectV2']
    pid = project['id']
    fields = {f['name']: f for f in project['fields']['nodes'] if f}
    repo = 'repository(owner:"hexenwail",name:"hexenwail")'
    additions = []
    membership = 'id projectItems(first:50,includeArchived:true){nodes{id isArchived project{id}}}'
    for connection in ('issues', 'pullRequests'):
        for content in pages(repo, connection, membership, 'states:OPEN,'):
            item = next((v for v in content['projectItems']['nodes']
                         if v['project']['id'] == pid), None)
            if not item:
                additions.append(mutation('addProjectV2ItemById', projectId=pid, contentId=content['id']))
            elif item['isArchived']:
                additions.append(mutation('unarchiveProjectV2Item', projectId=pid, itemId=item['id']))
    # GitHub's project listing can lag additions. Use the mutation response for
    # new items so the first sync also sets their status and vote count.
    items = {item['id']: item for item in pages(PROJECT, 'items', ITEM)}
    for result in apply(additions, dry_run, 'item{' + ITEM + '}'):
        item = result['item']
        items[item['id']] = item
    changes = []
    for item in items.values():
        content = item['content']
        if not content or content['repository']['nameWithOwner'] != REPO:
            continue
        ids = dict(projectId=pid, itemId=item['id'])
        if item['isArchived']:
            continue
        if content['closedAt'] and datetime.fromisoformat(content['closedAt'].replace('Z', '+00:00')) <= now - timedelta(days=30):
            changes.append(mutation('archiveProjectV2Item', **ids))
            continue
        old = {v['field']['name']: v.get('name', v.get('date', v.get('number')))
               for v in item['fieldValues']['nodes'] if v.get('field')}
        for name, value in values(content, old, now.date().isoformat()).items():
            field = fields[name]
            if value is None:
                changes.append(mutation('clearProjectV2ItemFieldValue', **ids, fieldId=field['id']))
                continue
            if field['dataType'] == 'SINGLE_SELECT':
                value = {'singleSelectOptionId': next(o['id'] for o in field['options'] if o['name'] == value)}
            else:
                value = {field['dataType'].lower(): value}
            changes.append(mutation('updateProjectV2ItemFieldValue', **ids, fieldId=field['id'], value=value))
    print(f'{len(items)} project items, {len(additions)} additions/restorations, {len(changes)} updates')
    apply(changes, dry_run)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dry-run', action='store_true')
    main(parser.parse_args().dry_run)

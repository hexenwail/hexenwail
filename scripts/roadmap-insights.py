"""Refresh the generated section of the public roadmap README."""
import argparse
from collections import Counter
from datetime import datetime, timedelta, timezone

from roadmap import PROJECT, REPO, component, graphql, pages


REPOSITORY = 'repository(owner:"hexenwail",name:"hexenwail")'
START = '<!-- roadmap-insights:start -->'
END = '<!-- roadmap-insights:end -->'


def weekly_counts(today):
    # Four complete seven-day windows; don't compare a partial day with a full one.
    edges = [today - timedelta(days=7 * n) for n in range(4, -1, -1)]
    days = [d.isoformat() for d in edges]
    merged = Counter()
    for pr in pages(REPOSITORY, 'pullRequests', 'mergedAt updatedAt',
                    'states:MERGED,orderBy:{field:UPDATED_AT,direction:DESC},', first=100):
        if pr['updatedAt'][:10] < days[0]:
            break
        merged[pr['mergedAt'][:10]] += 1

    # Work backwards from the current open count. Count reopens as additions,
    # not as newly filed issues, and undo today's changes before the first sample.
    data = graphql('{' + REPOSITORY + '{issues(states:OPEN){totalCount}}}')
    count = data['repository']['issues']['totalCount']
    since = f'since:"{days[0]}T00:00:00Z"'
    filters = f'{since},itemTypes:[CLOSED_EVENT,REOPENED_EVENT],'
    event = '__typename ...on ClosedEvent{createdAt} ...on ReopenedEvent{createdAt}'
    query = ('id createdAt timelineItems(' + filters + 'first:20){pageInfo{hasNextPage endCursor}'
             ' nodes{' + event + '}}')
    delta = Counter()
    for issue in pages(REPOSITORY, 'issues', query, 'filterBy:{' + since + '},', first=100):
        delta[issue['createdAt'][:10]] += 1
        timeline = issue['timelineItems']
        info = timeline['pageInfo']
        if info['hasNextPage']:
            path = 'node(id:"' + issue['id'] + '"){...on Issue'
            timeline['nodes'].extend(pages(path, 'timelineItems', event, filters, cursor=info['endCursor']))
        for change in timeline['nodes']:
            delta[change['createdAt'][:10]] += 1 if change['__typename'] == 'ReopenedEvent' else -1

    throughput, backlog = {}, {}
    for i in range(4):
        label = (edges[i+1] - timedelta(days=1)).isoformat()
        throughput[label] = sum(n for day, n in merged.items() if days[i] <= day < days[i+1])
        backlog[label] = count - sum(n for day, n in delta.items() if day >= days[i+1])
    return throughput, backlog


def open_bugs():
    bugs = Counter()
    for issue in pages(REPOSITORY, 'issues', 'title labels(first:100){nodes{name}}',
                       'states:OPEN,labels:["bug"],'):
        labels = {label['name'] for label in issue['labels']['nodes']}
        bugs[component(issue, labels) or 'Unclassified'] += 1
    return dict(bugs.most_common())


def chart(title, rows):
    if not rows:
        return f'### {title}\n\nNone open.'
    peak = max(rows.values()) or 1
    lines = [f'{label:14} {n:4}  ' + '█' * (max(1, round(24 * n / peak)) if n else 0)
             for label, n in rows.items()]
    return f'### {title}\n\n```text\n' + '\n'.join(lines) + '\n```'


def update(readme, charts):
    if START not in readme and END not in readme:
        return readme.rstrip() + '\n\n' + START + '\n' + charts + '\n' + END
    if readme.count(START) != 1 or readme.count(END) != 1 or readme.index(START) > readme.index(END):
        raise ValueError('Ambiguous roadmap insight markers; refusing to overwrite the guide')
    return readme.partition(START)[0] + START + '\n' + charts + '\n' + END + readme.partition(END)[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--publish', action='store_true', help='write the project README instead of previewing')
    args = parser.parse_args()
    today = datetime.now(timezone.utc).date()
    throughput, backlog = weekly_counts(today)
    charts = '\n\n'.join(['## Roadmap insights',
                         f'Updated {today} UTC. Weekly samples show the last day of each seven-day period.',
                         chart('Pull requests merged per week', throughput),
                         chart('Open issues at week end', backlog),
                         chart('Open bugs by component today', open_bugs())])
    if not args.publish:
        print(charts)
        return
    project = graphql('{' + PROJECT + '{id readme}}}')['organization']['projectV2']
    readme = update(project['readme'] or '', charts)
    if readme != project['readme']:
        graphql('mutation($input:UpdateProjectV2Input!){updateProjectV2(input:$input){projectV2{id}}}',
                input={'projectId': project['id'], 'readme': readme})
        print('Published roadmap insights for ' + REPO)


if __name__ == '__main__':
    main()

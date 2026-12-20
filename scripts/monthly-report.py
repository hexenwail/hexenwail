"""Preview a completed UTC month's report with gh. Only --publish writes to GitHub."""
import argparse
from datetime import date, datetime, timedelta, timezone
import json
import re
import subprocess
import unicodedata
from urllib.parse import quote

from roadmap import REPO, component, graphql, pages


REPOSITORY = 'repository(owner:"hexenwail",name:"hexenwail")'
URL = f'https://github.com/{REPO}'
BRANCH = 'refs/heads/monthly-reports'


def month_range(month, today):
    current = today.replace(day=1)
    if not month:
        last = current - timedelta(days=1)
        return last.replace(day=1), last
    if not re.fullmatch(r'[0-9]{4}-(0[1-9]|1[0-2])', month) or not '1970-01' <= month < current.isoformat()[:7]:
        raise ValueError('Choose a completed UTC month in YYYY-MM format (1970 or later).')
    first = date.fromisoformat(month + '-01')
    return first, (first + timedelta(days=31)).replace(day=1) - timedelta(days=1)


def plain(text):
    # Keep the same plain text in the feed and in the Discussion's link labels.
    return ''.join(c for c in ' '.join(text.split()) if not unicodedata.category(c).startswith('C'))


def markdown(text):
    return re.sub(r'[\\`*_{}\[\]()<>!~|&@#$]', lambda m: f'&#{ord(m[0])};', text)


def report(first, last):
    counts = graphql('''query($merged:String!, $closed:String!) {
        merged:search(type:ISSUE,query:$merged,first:1){issueCount}
        closed:search(type:ISSUE,query:$closed,first:1){issueCount}
    }''', merged=f'repo:{REPO} is:pr is:merged merged:{first}..{last}',
        closed=f'repo:{REPO} is:issue closed:{first}..{last}')
    merged = counts['merged']['issueCount']
    closed = counts['closed']['issueCount']

    # History is newest first. Pick one subject per roadmap area, preferring a
    # feature, fix or performance change over housekeeping in the same area.
    commits = 0
    highlights = {}
    history = REPOSITORY + '{defaultBranchRef{target{...on Commit'
    dates = f'since:"{first}T00:00:00Z",until:"{last}T23:59:59Z",'
    for commit in pages(history, 'history', 'oid message parents{totalCount}', dates, first=100):
        if commit['parents']['totalCount'] > 1:
            continue
        commits += 1
        title = plain(commit['message'].partition('\n')[0])
        if not title:
            continue
        area = component({'title': title}, set()) or 'Other'
        priority = bool(re.match(r'^(feat|fix|perf)\b', title))
        if area not in highlights or priority > highlights[area][0]:
            label = re.sub(r'^(feat|fix|perf)(\([^)]+\))?!?:\s+', '', title)
            label = re.sub(r'\s+\(#[0-9]+\)$', '', label)
            highlights[area] = (priority, {'area': area, 'title': label[:180], 'sha': commit['oid']})

    releases = [r for r in pages(REPOSITORY, 'releases', 'publishedAt tagName isDraft isPrerelease', first=100)
                if not r['isDraft'] and r['publishedAt'] and str(first) <= r['publishedAt'][:10] <= str(last)]
    releases.sort(key=lambda r: r['publishedAt'], reverse=True)

    def count(n, word):
        return f'{n} {word}' + ('' if n == 1 else 's')

    return {
        'summary': (f'{count(commits, "non-merge commit")} on master, {count(merged, "pull request")} merged, '
                    f'{count(closed, "issue")} closed and {count(len(releases), "release")} published.'),
        'highlights': [entry for _, entry in highlights.values()],
        'releases': [{'tag': r['tagName'], 'preview': r['isPrerelease']} for r in releases[:5]],
    }


def discussion(first, last, data):
    month = first.isoformat()[:7]
    title = f'Hexenwail development report: {first:%B %Y}'
    marker = f'<!-- hexenwail-monthly:{month} -->'
    lines = [marker, '', data['summary']]
    if data['highlights']:
        lines.extend(['', '### Highlights by area', ''])
        for change in data['highlights']:
            link = f"{URL}/commit/{change['sha']}"
            lines.append(f"- **{change['area']}**: [{markdown(change['title'])}]({link})")
    if data['releases']:
        lines.extend(['', '### Latest releases this month', ''])
        for release in data['releases']:
            tag = release['tag']
            preview = ' (pre-release)' if release['preview'] else ''
            lines.append(f"- [{markdown(plain(tag))}]({URL}/releases/tag/{quote(tag, safe='')}){preview}")
    lines.extend(['', f'[Commits]({URL}/commits/master/?since={first}&until={last}) · '
                  f'[All releases]({URL}/releases) · [Development hub](https://hexenwail.github.io/development/#reports)',
                  '', f'Generated from GitHub activity for {first} through {last} (UTC). '
                  'Changes on master may not be in a release yet.'])
    return title, marker, '\n'.join(lines)


def announce(repo, title, marker, body):
    category = next(c['id'] for c in repo['discussionCategories']['nodes'] if c['slug'] == 'announcements')
    # Scan the actual category, not the eventually consistent search index.
    # A user quoting the marker must never become an update target.
    for item in pages(REPOSITORY, 'discussions', 'id number title body viewerDidAuthor author{__typename login}',
                      f'categoryId:"{category}",'):
        author = item['author'] or {}
        actions = author.get('__typename') == 'Bot' and author['login'] in ('github-actions', 'github-actions[bot]')
        if not (item['viewerDidAuthor'] or actions) or not item['body'].startswith(marker):
            continue
        if (item['title'], item['body']) != (title, body):
            graphql('''mutation($input:UpdateDiscussionInput!){
                updateDiscussion(input:$input){discussion{number}}}''',
                    input=dict(discussionId=item['id'], title=title, body=body))
        return item['number']
    created = graphql('''mutation($input:CreateDiscussionInput!){
        createDiscussion(input:$input){discussion{number}}}''',
                      input=dict(repositoryId=repo['id'], categoryId=category, title=title, body=body))
    return created['createDiscussion']['discussion']['number']


def git_api(path, payload, method='POST'):
    result = subprocess.run(['gh', 'api', '--method', method, f'repos/{REPO}/git/{path}', '--input', '-'],
                            input=json.dumps(payload), text=True, stdout=subprocess.PIPE, check=True)
    return json.loads(result.stdout)


def publish(month, data, title, marker, body):
    repo = graphql('query($branch:String!){' + REPOSITORY + '''{
        id discussionCategories(first:100){nodes{id slug}}
        ref(qualifiedName:$branch){target{oid ...on Commit{
            tree{oid} file(path:"reports.json"){object{...on Blob{text}}}
        }}}
    }}''', branch=BRANCH)['repository']
    head = repo['ref']['target'] if repo['ref'] else None
    archive = json.loads(head['file']['object']['text']) if head else {}
    number = announce(repo, title, marker, body)
    print(f'\n[Discussion #{number}]({URL}/discussions/{number})')
    data['discussion'] = number
    if archive.get(month) == data:
        return
    archive[month] = data
    # Bootstrap an orphan data branch without copying engine history or workflows.
    # Never force a ref update: a competing writer must not lose its reports.
    tree = {'tree': [{'path': 'reports.json', 'mode': '100644', 'type': 'blob',
                      'content': json.dumps(archive, sort_keys=True, ensure_ascii=False) + '\n'}]}
    if head:
        tree['base_tree'] = head['tree']['oid']
    commit = git_api('commits', {'message': title, 'tree': git_api('trees', tree)['sha'],
                                 'parents': [head['oid']] if head else []})
    if head:
        git_api(BRANCH, {'sha': commit['sha']}, 'PATCH')
    else:
        git_api('refs', {'ref': BRANCH, 'sha': commit['sha']})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--month', help='YYYY-MM; defaults to the previous UTC month')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--dry-run', action='store_true', help='preview only (default)')
    mode.add_argument('--publish', action='store_true', help='update Announcements and the website feed')
    args = parser.parse_args()
    try:
        first, last = month_range(args.month, datetime.now(timezone.utc).date())
    except ValueError as error:
        parser.error(str(error))
    data = report(first, last)
    title, marker, body = discussion(first, last, data)
    print(f'# {title}\n\n{body}')
    if args.publish:
        publish(first.isoformat()[:7], data, title, marker, body)


if __name__ == '__main__':
    main()

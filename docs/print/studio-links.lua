-- Studio edition: the studio may not have access to the repository, so links to its files
-- become plain text (the text already names the document or path). Web and in-page links stay.
function Link(link)
  if not link.target:match('^%a[%w+.-]*:') and not link.target:match('^#') then
    return link.content
  end
  return link
end
